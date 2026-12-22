package com.usbcamstudio.app

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Byte-for-byte mirror of src/protocol/UsbCamProtocol.h (little-endian).
 */
object Protocol {
    const val MAGIC: Int = 0x43425355 // 'USBC'
    const val VERSION: Byte = 1
    const val DEFAULT_PORT: Int = 27189
    const val HEADER_SIZE: Int = 24
    const val MAX_PAYLOAD_SIZE: Int = 16 * 1024 * 1024

    // Packet types
    const val PKT_HELLO: Byte = 0x01
    const val PKT_START_STREAM: Byte = 0x02
    const val PKT_STOP_STREAM: Byte = 0x03
    const val PKT_VIDEO_PACKET: Byte = 0x04
    const val PKT_CAMERA_CONTROL: Byte = 0x05
    const val PKT_TELEMETRY: Byte = 0x06
    const val PKT_PING: Byte = 0x07
    const val PKT_PONG: Byte = 0x08
    const val PKT_ERROR: Byte = 0x09
    const val PKT_REQUEST_KEYFRAME: Byte = 0x0A

    // Flags
    const val FLAG_NONE: Short = 0
    const val FLAG_KEYFRAME: Short = 1
    const val FLAG_CODEC_CONFIG: Short = 2
    const val FLAG_END_OF_STREAM: Short = 4

    // Performance modes
    const val PERF_ULTRA_LOW_LATENCY: Int = 0
    const val PERF_BALANCED: Int = 1
    const val PERF_HIGH_QUALITY: Int = 2

    // Camera facing
    const val CAMERA_BACK: Int = 0
    const val CAMERA_FRONT: Int = 1

    // Control IDs
    const val CTRL_SWITCH_CAMERA: Int = 1
    const val CTRL_AUTOFOCUS: Int = 2
    const val CTRL_MANUAL_FOCUS: Int = 3
    const val CTRL_EXPOSURE_COMP: Int = 4
    const val CTRL_WHITE_BALANCE: Int = 5
    const val CTRL_ZOOM: Int = 6
    const val CTRL_FLASHLIGHT: Int = 7
    const val CTRL_BRIGHTNESS: Int = 8
    const val CTRL_CONTRAST: Int = 9
    const val CTRL_BITRATE: Int = 10
    const val CTRL_TRIGGER_AF: Int = 11

    data class PacketHeader(
        val magic: Int,
        val version: Byte,
        val type: Byte,
        val flags: Short,
        val timestampUs: Long,
        val sequence: Int,
        val payloadSize: Int
    )

    data class StartStreamRequest(
        val width: Int,
        val height: Int,
        val fps: Int,
        val codec: Int,
        val cameraFacing: Int,
        val perfMode: Int,
        val bitrateBps: Int,
        val keyframeSec: Int
    )

    fun encodeHeader(
        type: Byte,
        flags: Short,
        timestampUs: Long,
        sequence: Int,
        payloadSize: Int
    ): ByteArray {
        val buf = ByteBuffer.allocate(HEADER_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        buf.putInt(MAGIC)
        buf.put(VERSION)
        buf.put(type)
        buf.putShort(flags)
        buf.putLong(timestampUs)
        buf.putInt(sequence)
        buf.putInt(payloadSize)
        return buf.array()
    }

    fun decodeHeader(bytes: ByteArray): PacketHeader {
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        return PacketHeader(
            magic = buf.int,
            version = buf.get(),
            type = buf.get(),
            flags = buf.short,
            timestampUs = buf.long,
            sequence = buf.int,
            payloadSize = buf.int
        )
    }

    fun decodeStartStream(bytes: ByteArray): StartStreamRequest {
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val width = buf.short.toInt() and 0xFFFF
        val height = buf.short.toInt() and 0xFFFF
        val fps = buf.get().toInt() and 0xFF
        val codec = buf.get().toInt() and 0xFF
        val facing = buf.get().toInt() and 0xFF
        val perfMode = buf.get().toInt() and 0xFF
        val bitrate = buf.int
        val keySec = buf.short.toInt() and 0xFFFF
        return StartStreamRequest(width, height, fps, codec, facing, perfMode, bitrate, keySec)
    }

    fun decodeControl(bytes: ByteArray): Pair<Int, Int> {
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val id = buf.short.toInt() and 0xFFFF
        buf.short // reserved
        val value = buf.int
        return Pair(id, value)
    }

    fun encodeTelemetry(
        batteryPercent: Int,
        thermalStatus: Int,
        batteryTempTenthsC: Int,
        zoomHundredths: Int,
        maxZoomHundredths: Int,
        cameraFacing: Int,
        capabilitiesFlags: Int,
        droppedFrames: Int,
        encodedFpsTenths: Int,
        actualBitrateBps: Int
    ): ByteArray {
        val buf = ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN)
        buf.put(batteryPercent.coerceIn(0, 100).toByte())
        buf.put(thermalStatus.coerceIn(0, 255).toByte())
        buf.putShort(batteryTempTenthsC.toShort())
        buf.putShort(zoomHundredths.toShort())
        buf.putShort(maxZoomHundredths.toShort())
        buf.put(cameraFacing.toByte())
        buf.put(capabilitiesFlags.toByte())
        buf.putShort(0) // reserved
        buf.putInt(droppedFrames)
        buf.putInt(encodedFpsTenths)
        buf.putInt(actualBitrateBps)
        return buf.array()
    }

    fun encodePong(hostTimestampUs: Long, deviceTimestampUs: Long): ByteArray {
        val buf = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
        buf.putLong(hostTimestampUs)
        buf.putLong(deviceTimestampUs)
        return buf.array()
    }
}
