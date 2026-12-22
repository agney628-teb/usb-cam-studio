package com.usbcamstudio.app

import android.os.Build
import android.os.SystemClock
import android.util.Log
import java.io.BufferedInputStream
import java.io.DataInputStream
import java.io.IOException
import java.io.OutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

/**
 * Localhost-only TCP server (127.0.0.1:27189) tunneled over USB via `adb forward`.
 * Never binds to external network interfaces — completely offline and local.
 * All socket I/O runs strictly on background threads; old sockets can never close new ones.
 */
class StreamServer(
    private val port: Int = Protocol.DEFAULT_PORT,
    private val onClientChanged: (Boolean) -> Unit,
    private val onStartStream: (Protocol.StartStreamRequest) -> Unit,
    private val onStopStream: () -> Unit,
    private val onControl: (Int, Int) -> Unit,
    private val onRequestKeyframe: () -> Unit,
    private val getHelloJson: () -> String
) {
    private val running = AtomicBoolean(false)
    private var serverSocket: ServerSocket? = null
    @Volatile private var clientSocket: Socket? = null
    private var outputStream: OutputStream? = null
    private var acceptThread: Thread? = null
    private val sendLock = Any()
    private val seq = AtomicInteger(0)

    fun start() {
        if (running.getAndSet(true)) return
        acceptThread = Thread({ runAcceptLoop() }, "UsbCamTcpServer").apply { start() }
    }

    fun stop() {
        running.set(false)
        closeClient(clientSocket)
        try { serverSocket?.close() } catch (_: Exception) {}
        serverSocket = null
        acceptThread?.join(500)
        acceptThread = null
    }

    fun isClientConnected(): Boolean {
        val s = clientSocket
        return s != null && !s.isClosed && s.isConnected
    }

    fun sendPacket(type: Byte, flags: Short, timestampUs: Long, payload: ByteArray, expectedSock: Socket? = null): Boolean {
        val targetSock: Socket
        synchronized(sendLock) {
            val cur = clientSocket ?: return false
            if (expectedSock != null && cur !== expectedSock) return false
            val out = outputStream ?: return false
            targetSock = cur
            try {
                val hdr = Protocol.encodeHeader(type, flags, timestampUs, seq.incrementAndGet(), payload.size)
                out.write(hdr)
                if (payload.isNotEmpty()) out.write(payload)
                out.flush()
                return true
            } catch (e: IOException) {
                Log.w(TAG, "sendPacket IO error (type=$type): ${e.message}")
            } catch (e: Exception) {
                Log.e(TAG, "sendPacket unexpected error (type=$type)", e)
                return false
            }
        }
        closeClient(targetSock)
        return false
    }

    fun sendVideoPacket(data: ByteArray, timestampUs: Long, flags: Short) {
        sendPacket(Protocol.PKT_VIDEO_PACKET, flags, timestampUs, data)
    }

    fun sendTelemetry(payload: ByteArray) {
        sendPacket(Protocol.PKT_TELEMETRY, Protocol.FLAG_NONE, SystemClock.elapsedRealtimeNanos() / 1000L, payload)
    }

    fun sendError(msg: String) {
        sendPacket(Protocol.PKT_ERROR, Protocol.FLAG_NONE, SystemClock.elapsedRealtimeNanos() / 1000L, msg.toByteArray(Charsets.UTF_8))
    }

    private fun runAcceptLoop() {
        try {
            val srv = ServerSocket(port, 4, InetAddress.getByName("127.0.0.1"))
            srv.reuseAddress = true
            serverSocket = srv
            Log.i(TAG, "TCP server listening on 127.0.0.1:$port")

            while (running.get()) {
                val sock = try {
                    srv.accept()
                } catch (e: IOException) {
                    if (running.get()) Log.w(TAG, "accept() error: ${e.message}")
                    break
                }

                // Close any previous client cleanly before installing the new one
                closeClient(clientSocket)

                try {
                    sock.tcpNoDelay = true
                    sock.sendBufferSize = 128 * 1024
                    sock.receiveBufferSize = 32 * 1024
                } catch (_: Exception) {}

                synchronized(sendLock) {
                    clientSocket = sock
                    outputStream = sock.getOutputStream()
                }
                Log.i(TAG, "Client connected: ${sock.remoteSocketAddress}")
                onClientChanged(true)

                // Handle this client on its own reader thread so accept loop never blocks
                Thread({
                    try {
                        val hello = getHelloJson().toByteArray(Charsets.UTF_8)
                        sendPacket(Protocol.PKT_HELLO, Protocol.FLAG_NONE, SystemClock.elapsedRealtimeNanos() / 1000L, hello, sock)
                        readClientLoop(sock)
                    } catch (e: Exception) {
                        Log.w(TAG, "Client loop ended: ${e.message}")
                    } finally {
                        val wasActive = (clientSocket === sock)
                        closeClient(sock)
                        if (wasActive) {
                            Log.i(TAG, "Active client disconnected — stopping camera stream.")
                            onStopStream()
                            onClientChanged(false)
                        }
                    }
                }, "UsbCamTcpClient").start()
            }
        } catch (e: Exception) {
            Log.e(TAG, "TCP server failed", e)
        } finally {
            closeClient(clientSocket)
        }
    }

    private fun readClientLoop(sock: Socket) {
        val input = DataInputStream(BufferedInputStream(sock.getInputStream(), 8192))
        val hdrBuf = ByteArray(Protocol.HEADER_SIZE)

        while (running.get() && !sock.isClosed && clientSocket === sock) {
            try {
                input.readFully(hdrBuf)
            } catch (e: IOException) {
                Log.i(TAG, "Client EOF / read error: ${e.message}")
                break
            }

            val hdr = Protocol.decodeHeader(hdrBuf)
            if (hdr.magic != Protocol.MAGIC || hdr.version != Protocol.VERSION ||
                hdr.payloadSize < 0 || hdr.payloadSize > Protocol.MAX_PAYLOAD_SIZE
            ) {
                Log.w(TAG, "Invalid packet header: magic=0x${hdr.magic.toString(16)} ver=${hdr.version} sz=${hdr.payloadSize}")
                break
            }

            val payload = ByteArray(hdr.payloadSize)
            if (hdr.payloadSize > 0) {
                try {
                    input.readFully(payload)
                } catch (e: IOException) {
                    Log.i(TAG, "Client EOF reading payload: ${e.message}")
                    break
                }
            }

            when (hdr.type) {
                Protocol.PKT_START_STREAM -> {
                    if (payload.size >= 16) {
                        val req = Protocol.decodeStartStream(payload)
                        Log.i(TAG, "START_STREAM: ${req.width}x${req.height}@${req.fps} facing=${req.cameraFacing} bitrate=${req.bitrateBps}")
                        onStartStream(req)
                    }
                }
                Protocol.PKT_STOP_STREAM -> {
                    Log.i(TAG, "STOP_STREAM received")
                    onStopStream()
                }
                Protocol.PKT_CAMERA_CONTROL -> {
                    if (payload.size >= 8) {
                        val (id, value) = Protocol.decodeControl(payload)
                        onControl(id, value)
                    }
                }
                Protocol.PKT_REQUEST_KEYFRAME -> onRequestKeyframe()
                Protocol.PKT_PING -> {
                    if (payload.size >= 8) {
                        val bb = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN)
                        val hostTs = bb.long
                        val devTs = SystemClock.elapsedRealtimeNanos() / 1000L
                        val pong = Protocol.encodePong(hostTs, devTs)
                        sendPacket(Protocol.PKT_PONG, Protocol.FLAG_NONE, devTs, pong, sock)
                    }
                }
            }
        }
    }

    private fun closeClient(target: Socket?) {
        if (target == null) return
        synchronized(sendLock) {
            if (clientSocket === target) {
                try { outputStream?.close() } catch (_: Exception) {}
                outputStream = null
                clientSocket = null
            }
        }
        try { target.close() } catch (_: Exception) {}
    }

    companion object {
        private const val TAG = "UsbCamStudio"

        fun buildHelloJson(resolutionsJson: String, batteryPct: Int, tempTenthsC: Int, maxZoom: Float, torch: Boolean): String {
            val model = "${Build.MANUFACTURER} ${Build.MODEL}".replace("\"", "")
            return """{"model":"$model","manufacturer":"${Build.MANUFACTURER}","androidVersion":"${Build.VERSION.RELEASE}","sdk":${Build.VERSION.SDK_INT},"battery":$batteryPct,"tempC":${tempTenthsC / 10.0},"maxZoom":$maxZoom,"torch":$torch,"resolutions":$resolutionsJson}"""
        }
    }
}
