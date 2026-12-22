using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Forms;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using UsbCamStudio.Models;
using UsbCamStudio.Native;
using UsbCamStudio.Services;
using Color = System.Windows.Media.Color;
using MessageBox = System.Windows.MessageBox;

namespace UsbCamStudio.Views;

public partial class MainWindow : Window
{
    private readonly AppSettings _settings;
    private readonly AdbManager _adb;
    private readonly PerfMonitor _perf;
    private readonly DispatcherTimer _statsTimer;
    private readonly DispatcherTimer _usbPollTimer;

    private NotifyIcon? _trayIcon;
    private bool _exiting;
    private bool _suppressUiEvents = true;
    private bool _engineInitialized;
    private bool _isStreaming;
    private bool _startingStream;
    private bool _pollingUsb;
    private bool _autoConnectAttemptedForSerial;
    private string _lastDeviceSerial = string.Empty;

    private DeviceInfo? _currentDevice;
    private byte _currentFacing = Protocol.CAMERA_BACK;
    private int _phoneBatteryPct;
    private float _phoneTempC;
    private int _consecutiveHighDrops;

    private WriteableBitmap? _previewBitmap;
    private readonly object _bitmapLock = new();
    private byte[]? _previewBuffer;
    private int _previewW;
    private int _previewH;
    private int _previewStride;
    private int _previewRenderQueued;
    private FullscreenPreviewWindow? _fullscreenWindow;

    // Hold delegates alive so GC never collects native function pointers!
    private EngineInterop.PreviewCallback? _previewCb;
    private EngineInterop.StateCallback? _stateCb;
    private EngineInterop.HelloCallback? _helloCb;
    private EngineInterop.TelemetryCallback? _telemetryCb;

    public MainWindow()
    {
        _settings = AppSettings.Load();
        _adb = new AdbManager();
        _perf = new PerfMonitor();

        InitializeComponent();

        PopulateDropdowns();
        ApplySettingsToUi();
        SetupTrayIcon();
        InitNativeEngine();
        UpdateVCamStatus();

        _statsTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(500) };
        _statsTimer.Tick += OnStatsTick;
        _statsTimer.Start();

        _usbPollTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
        _usbPollTimer.Tick += async (_, _) => await PollUsbDevicesAsync();
        _usbPollTimer.Start();

        Loaded += async (_, _) => await PollUsbDevicesAsync();
    }

    private void PopulateDropdowns()
    {
        _suppressUiEvents = true;
        CmbResolution.ItemsSource = StreamPresets.Resolutions;
        CmbFps.ItemsSource = StreamPresets.FrameRates.Select(f => $"{f} FPS").ToList();
        CmbPerfMode.ItemsSource = StreamPresets.PerfModes;
        CmbWhiteBalance.ItemsSource = StreamPresets.WhiteBalanceModes;
        CmbRotation.ItemsSource = StreamPresets.Rotations.Select(r => $"{r}°").ToList();
        _suppressUiEvents = false;
    }

    private void ApplySettingsToUi()
    {
        _suppressUiEvents = true;
        CmbResolution.SelectedIndex = Array.FindIndex(StreamPresets.Resolutions,
            r => r.Width == _settings.Width && r.Height == _settings.Height) is var idx && idx >= 0 ? idx : 1;
        CmbFps.SelectedIndex = Array.IndexOf(StreamPresets.FrameRates, _settings.Fps) is var fIdx && fIdx >= 0 ? fIdx : 1;
        CmbPerfMode.SelectedIndex = Array.FindIndex(StreamPresets.PerfModes, m => m.Code == _settings.PerfMode) is var pIdx && pIdx >= 0 ? pIdx : 0;
        TxtPerfDesc.Text = StreamPresets.PerfModes[CmbPerfMode.SelectedIndex].Description;

        _currentFacing = _settings.CameraFacing;
        ChkPreviewEnabled.IsChecked = _settings.PreviewEnabled;
        ChkAutoConnect.IsChecked = _settings.AutoConnect;
        ChkMinToTray.IsChecked = _settings.MinimizeToTray;
        ChkAutoFallback.IsChecked = _settings.AutoResolutionFallback;
        ChkAutofocus.IsChecked = _settings.Autofocus;
        SldFocus.Value = _settings.ManualFocus;
        SldExposure.Value = _settings.ExposureComp;
        CmbWhiteBalance.SelectedIndex = Math.Clamp(_settings.WhiteBalance, 0, StreamPresets.WhiteBalanceModes.Length - 1);
        SldZoom.Value = Math.Clamp(_settings.ZoomHundredths, 100, 400);
        SldBrightness.Value = _settings.Brightness;
        SldContrast.Value = _settings.Contrast;
        ChkFlipH.IsChecked = _settings.FlipH;
        ChkFlipV.IsChecked = _settings.FlipV;
        CmbRotation.SelectedIndex = Array.IndexOf(StreamPresets.Rotations, _settings.RotationDeg) is var rIdx && rIdx >= 0 ? rIdx : 0;
        _suppressUiEvents = false;
    }

    private void SetupTrayIcon()
    {
        _trayIcon = new NotifyIcon
        {
            Text = "USB Cam Studio",
            Icon = System.Drawing.SystemIcons.Application,
            Visible = true
        };
        var menu = new ContextMenuStrip();
        menu.Items.Add("Open USB Cam Studio", null, (_, _) => Dispatcher.Invoke(RestoreFromTray));
        menu.Items.Add("Start / Stop Camera", null, (_, _) => Dispatcher.Invoke(() =>
        {
            if (_isStreaming) OnStopClick(this, new RoutedEventArgs());
            else OnStartClick(this, new RoutedEventArgs());
        }));
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add("Exit", null, (_, _) => Dispatcher.Invoke(ExitApp));
        _trayIcon.ContextMenuStrip = menu;
        _trayIcon.DoubleClick += (_, _) => Dispatcher.Invoke(RestoreFromTray);
    }

    private void InitNativeEngine()
    {
        try
        {
            if (EngineInterop.UsbCam_Init() != 0)
            {
                _engineInitialized = true;
                _previewCb = OnNativePreviewFrame;
                _stateCb = OnNativeStateChanged;
                _helloCb = OnNativeHello;
                _telemetryCb = OnNativeTelemetry;

                EngineInterop.UsbCam_SetPreviewCallback(_previewCb, IntPtr.Zero);
                EngineInterop.UsbCam_SetPreviewEnabled(_settings.PreviewEnabled ? 1 : 0);
                EngineInterop.UsbCam_SetStateCallback(_stateCb, IntPtr.Zero);
                EngineInterop.UsbCam_SetHelloCallback(_helloCb, IntPtr.Zero);
                EngineInterop.UsbCam_SetTelemetryCallback(_telemetryCb, IntPtr.Zero);
                PushTransform();
                AppLogger.Info("Native video engine initialized.");
            }
            else
            {
                TxtFooterStatus.Text = "Warning: Failed to initialize native video engine.";
            }
        }
        catch (Exception ex)
        {
            AppLogger.Error("Failed to load UsbCamStudioEngine.dll", ex);
            TxtFooterStatus.Text = $"Native engine unavailable: {ex.Message}";
        }
    }

    private void UpdateVCamStatus()
    {
        bool reg = NativeUvcDetector.IsVirtualCameraRegistered();
        VCamDot.Fill = new SolidColorBrush(reg ? Color.FromRgb(0x22, 0xC5, 0x5E) : Color.FromRgb(0xF5, 0x9E, 0x0B));
        TxtVCamStatus.Text = reg ? "VCam: Ready" : "VCam: Not Registered";
        BtnRegisterVCam.Content = reg ? "Re-register VCam" : "Register VCam";
    }

    private async Task PollUsbDevicesAsync()
    {
        if (_pollingUsb) return;
        _pollingUsb = true;
        try
        {
            var uvcName = NativeUvcDetector.DetectAndroidUvcCamera();
            if (!string.IsNullOrEmpty(uvcName))
            {
                UvcBanner.Visibility = Visibility.Visible;
                TxtUvcBanner.Text = $"Native USB UVC webcam detected: \"{uvcName}\". You can select it directly in Streamlabs OBS with zero companion app overhead!";
            }
            else
            {
                UvcBanner.Visibility = Visibility.Collapsed;
            }

            if (!_adb.IsAdbAvailable)
            {
                UsbDot.Fill = new SolidColorBrush(Color.FromRgb(0xEF, 0x44, 0x44));
                TxtUsbStatus.Text = "ADB missing";
                TxtOverlayTitle.Text = "ADB platform-tools not found";
                TxtOverlayBody.Text = "Place adb.exe, AdbWinApi.dll, and AdbWinUsbApi.dll inside the 'platform-tools' folder next to UsbCamStudio.exe.";
                return;
            }

            var dev = await _adb.DetectDeviceAsync();
            _currentDevice = dev;

            if (dev == null)
            {
                if (!string.IsNullOrEmpty(_lastDeviceSerial))
                {
                    _lastDeviceSerial = string.Empty;
                    _autoConnectAttemptedForSerial = false;
                    if (_isStreaming) StopStreamInternal("USB cable disconnected.");
                }
                UsbDot.Fill = new SolidColorBrush(Color.FromRgb(0x6B, 0x72, 0x80));
                TxtUsbStatus.Text = "No USB device";
                TxtPhoneName.Text = "Waiting for phone";
                BtnInstallApk.IsEnabled = false;
                TxtOverlayTitle.Text = "Connect your Android phone via USB";
                TxtOverlayBody.Text =
                    "1. Plug your phone in using a USB data cable.\n" +
                    "2. Enable Developer Options → USB Debugging on your phone.\n" +
                    "3. Allow USB debugging when prompted on your screen.\n" +
                    "4. Open the USB Cam Studio companion app on your phone.";
                return;
            }

            TxtPhoneName.Text = dev.DisplayName;

            if (dev.State == AdbDeviceState.Unauthorized)
            {
                UsbDot.Fill = new SolidColorBrush(Color.FromRgb(0xF5, 0x9E, 0x0B));
                TxtUsbStatus.Text = "Auth pending";
                BtnInstallApk.IsEnabled = false;
                TxtOverlayTitle.Text = "Allow USB Debugging on your phone";
                TxtOverlayBody.Text =
                    $"Device detected ({dev.DisplayName}), waiting for authorization.\n\n" +
                    "Unlock your Android phone, check \"Always allow from this computer\", and tap Allow.";
                return;
            }

            if (dev.State == AdbDeviceState.Offline)
            {
                UsbDot.Fill = new SolidColorBrush(Color.FromRgb(0xF5, 0x9E, 0x0B));
                TxtUsbStatus.Text = "USB offline";
                BtnInstallApk.IsEnabled = false;
                TxtOverlayTitle.Text = "USB connection offline";
                TxtOverlayBody.Text = "Unplug and reconnect your USB cable, or toggle USB Debugging off and on.";
                return;
            }

            // Authorized device connected!
            UsbDot.Fill = new SolidColorBrush(Color.FromRgb(0x22, 0xC5, 0x5E));
            TxtUsbStatus.Text = "USB Connected";
            BtnInstallApk.IsEnabled = AdbManager.LocateCompanionApk() != null;

            if (dev.Serial != _lastDeviceSerial)
            {
                _lastDeviceSerial = dev.Serial;
                _autoConnectAttemptedForSerial = false;
            }

            if (!dev.IsCompanionInstalled)
            {
                TxtOverlayTitle.Text = "Install USB Cam Studio companion app";
                TxtOverlayBody.Text =
                    $"{dev.DisplayName} is connected and authorized!\n\n" +
                    "Click 'Install Android App (APK)' below to install the lightweight companion app with your approval.";
            }
            else if (!_isStreaming)
            {
                TxtOverlayTitle.Text = $"{dev.DisplayName} is ready";
                TxtOverlayBody.Text = "Click 'Start Camera' to establish the ultra-low-latency USB tunnel and begin streaming to USB Cam Studio Virtual Camera.";

                if (_settings.AutoConnect && !_autoConnectAttemptedForSerial)
                {
                    _autoConnectAttemptedForSerial = true;
                    await StartStreamAsync();
                }
            }
        }
        finally
        {
            _pollingUsb = false;
        }
    }

    private async Task StartStreamAsync()
    {
        if (_startingStream) return;
        if (!_engineInitialized)
        {
            MessageBox.Show("Native video engine (UsbCamStudioEngine.dll) is not loaded.", "USB Cam Studio",
                MessageBoxButton.OK, MessageBoxImage.Error);
            return;
        }
        if (_currentDevice == null || _currentDevice.State != AdbDeviceState.Device)
        {
            TxtFooterStatus.Text = "Connect and authorize an Android phone via USB first.";
            return;
        }

        if (!_currentDevice.IsCompanionInstalled)
        {
            TxtFooterStatus.Text = "Companion app is not installed on the phone yet.";
            return;
        }

        _startingStream = true;
        BtnStart.IsEnabled = false;
        try
        {
            TxtFooterStatus.Text = "Establishing USB tunnel via ADB...";

            bool fwd = await _adb.SetupPortForwardAsync(_currentDevice.Serial, Protocol.DefaultPort);
            if (!fwd)
            {
                BtnStart.IsEnabled = true;
                TxtFooterStatus.Text = "Failed to establish ADB USB port forwarding.";
                return;
            }

            await _adb.LaunchCompanionAppAsync(_currentDevice.Serial);
            await Task.Delay(350); // Allow foreground TCP server on phone to bind cleanly

            var res = (ResolutionOption)(CmbResolution.SelectedItem ?? StreamPresets.Resolutions[1]);
            var fps = StreamPresets.FrameRates[Math.Max(0, CmbFps.SelectedIndex)];
            var mode = StreamPresets.PerfModes[Math.Max(0, CmbPerfMode.SelectedIndex)];
            uint bitrate = StreamPresets.RecommendBitrateBps(res.Width, fps, mode.Code);

            _settings.Width = res.Width;
            _settings.Height = res.Height;
            _settings.Fps = fps;
            _settings.PerfMode = mode.Code;
            _settings.Save();

            int ok = EngineInterop.UsbCam_ConnectAndStart(
                "127.0.0.1", Protocol.DefaultPort,
                res.Width, res.Height, fps, _currentFacing, mode.Code, bitrate, 1);

            if (ok != 0)
            {
                _isStreaming = true;
                BtnStop.IsEnabled = true;
                TxtFooterStatus.Text = $"Starting {res.Label} @ {fps} FPS ({mode.Name})...";
            }
            else
            {
                BtnStart.IsEnabled = true;
                TxtFooterStatus.Text = "Failed to start video stream.";
            }
        }
        finally
        {
            _startingStream = false;
        }
    }

    private void StopStreamInternal(string statusMessage)
    {
        if (_engineInitialized) EngineInterop.UsbCam_Stop();
        _isStreaming = false;
        BtnStart.IsEnabled = true;
        BtnStop.IsEnabled = false;
        LiveBadge.Visibility = Visibility.Collapsed;
        EmptyOverlay.Visibility = Visibility.Visible;
        TxtFooterStatus.Text = statusMessage;
        _phoneBatteryPct = 0;
        _phoneTempC = 0;
    }

    private void OnNativePreviewFrame(IntPtr bgraData, uint width, uint height, uint strideBytes, long timestampUs, IntPtr userData)
    {
        if (!_settings.PreviewEnabled || bgraData == IntPtr.Zero || width == 0 || height == 0) return;
        int w = (int)width;
        int h = (int)height;
        int stride = (int)strideBytes;
        int byteCount = stride * h;

        // Zero-allocation latest-frame slot: never queue stale frames into WPF Dispatcher!
        lock (_bitmapLock)
        {
            if (_previewBuffer == null || _previewBuffer.Length < byteCount)
                _previewBuffer = new byte[byteCount];
            Marshal.Copy(bgraData, _previewBuffer, 0, byteCount);
            _previewW = w;
            _previewH = h;
            _previewStride = stride;
        }

        // At most ONE render callback in flight at any time (drops outdated preview frames)
        if (System.Threading.Interlocked.Exchange(ref _previewRenderQueued, 1) != 0)
            return;

        Dispatcher.BeginInvoke(DispatcherPriority.Render, () =>
        {
            try
            {
                lock (_bitmapLock)
                {
                    if (_previewBuffer == null || _previewW <= 0 || _previewH <= 0) return;
                    if (_previewBitmap == null || _previewBitmap.PixelWidth != _previewW || _previewBitmap.PixelHeight != _previewH)
                    {
                        _previewBitmap = new WriteableBitmap(_previewW, _previewH, 96, 96, PixelFormats.Bgra32, null);
                        PreviewImage.Source = _previewBitmap;
                        _fullscreenWindow?.UpdateSource(_previewBitmap);
                    }
                    _previewBitmap.Lock();
                    try
                    {
                        int backStride = _previewBitmap.BackBufferStride;
                        unsafe
                        {
                            byte* dst = (byte*)_previewBitmap.BackBuffer;
                            fixed (byte* src = _previewBuffer)
                            {
                                if (backStride == _previewStride)
                                {
                                    Buffer.MemoryCopy(src, dst, (long)backStride * _previewH, (long)_previewStride * _previewH);
                                }
                                else
                                {
                                    int copyRow = Math.Min(backStride, _previewStride);
                                    for (int y = 0; y < _previewH; y++)
                                    {
                                        Buffer.MemoryCopy(src + (long)y * _previewStride, dst + (long)y * backStride, backStride, copyRow);
                                    }
                                }
                            }
                        }
                        _previewBitmap.AddDirtyRect(new Int32Rect(0, 0, _previewW, _previewH));
                    }
                    finally
                    {
                        _previewBitmap.Unlock();
                    }
                }
                if (EmptyOverlay.Visibility == Visibility.Visible)
                    EmptyOverlay.Visibility = Visibility.Collapsed;
                LiveBadge.Visibility = Visibility.Visible;
            }
            finally
            {
                System.Threading.Interlocked.Exchange(ref _previewRenderQueued, 0);
            }
        });
    }

    private void OnNativeStateChanged(int state, string message, IntPtr userData)
    {
        Dispatcher.BeginInvoke(() =>
        {
            TxtFooterStatus.Text = message;
            if (state == 0 || state == 4)
            {
                if (_isStreaming)
                {
                    _isStreaming = false;
                    BtnStart.IsEnabled = true;
                    BtnStop.IsEnabled = false;
                    LiveBadge.Visibility = Visibility.Collapsed;
                    EmptyOverlay.Visibility = Visibility.Visible;
                }
            }
        });
    }

    private void OnNativeHello(string jsonInfo, IntPtr userData)
    {
        AppLogger.Info($"Phone HELLO: {jsonInfo}");
        Dispatcher.BeginInvoke(() =>
        {
            try
            {
                using var doc = JsonDocument.Parse(jsonInfo);
                if (doc.RootElement.TryGetProperty("model", out var m))
                    TxtPhoneName.Text = m.GetString() ?? TxtPhoneName.Text;
                if (doc.RootElement.TryGetProperty("maxZoom", out var z))
                {
                    double maxZ = Math.Max(1.0, z.GetDouble());
                    SldZoom.Maximum = Math.Round(maxZ * 100);
                }
            }
            catch { }
        });
    }

    private void OnNativeTelemetry(byte batteryPercent, byte thermalStatus, short batteryTempTenthsC,
                                   ushort zoomHundredths, ushort maxZoomHundredths, byte cameraFacing,
                                   byte capabilitiesFlags, uint droppedCaptureFrames,
                                   uint encodedFpsTenths, uint actualBitrateBps, IntPtr userData)
    {
        _phoneBatteryPct = batteryPercent;
        _phoneTempC = batteryTempTenthsC / 10.0f;
        _currentFacing = cameraFacing;
        Dispatcher.BeginInvoke(() =>
        {
            if (maxZoomHundredths > 100) SldZoom.Maximum = maxZoomHundredths;
            ChkTorch.IsEnabled = (capabilitiesFlags & 1) != 0;
        });
    }

    private void OnStatsTick(object? sender, EventArgs e)
    {
        var (cpu, ramMb) = _perf.Sample();
        TxtStatCpu.Text = $"{cpu:F1}%";
        TxtStatRam.Text = $"{ramMb:F0} MB";

        if (!_engineInitialized) return;
        EngineInterop.UsbCam_GetStats(out var st);

        if (st.IsStreaming != 0)
        {
            TxtStatFps.Text = st.DecodedFps > 0 ? $"{st.DecodedFps:F1}" : "0.0";
            TxtStatLatency.Text = st.EstimatedLatencyMs > 0 ? $"{st.EstimatedLatencyMs:F1} ms" : "Syncing...";
            TxtStatBitrate.Text = st.BitrateBps > 0 ? $"{st.BitrateBps / 1_000_000.0:F2} Mbps" : "0.00 Mbps";
            TxtStatDropped.Text = st.DroppedFrames.ToString();
            TxtStatHw.Text = $"Decoder: {st.DecoderName} ({st.DecodeTimeMs:F1} ms)";
            TxtStatUsb.Text = $"USB Link: Active ({st.CurrentWidth}×{st.CurrentHeight})";
            TxtLiveBadge.Text = $"LIVE • {st.CurrentWidth}×{st.CurrentHeight} • {st.DecodedFps:F0} FPS";

            // Automatic resolution fallback when performance is insufficient
            if (_settings.AutoResolutionFallback && st.DroppedFrames > 40 && st.DecodedFps > 1 && st.DecodedFps < _settings.Fps * 0.6)
            {
                _consecutiveHighDrops++;
                if (_consecutiveHighDrops >= 8 && CmbResolution.SelectedIndex > 0)
                {
                    _consecutiveHighDrops = 0;
                    AppLogger.Warn("Auto-fallback triggered: lowering resolution to maintain stability.");
                    _suppressUiEvents = true;
                    CmbResolution.SelectedIndex -= 1;
                    _suppressUiEvents = false;
                    TxtFooterStatus.Text = "Auto-fallback: lowered resolution for smoother frame rate.";
                    _ = StartStreamAsync();
                }
            }
            else
            {
                _consecutiveHighDrops = 0;
            }
        }
        else
        {
            TxtStatFps.Text = "—";
            TxtStatLatency.Text = "—";
            TxtStatBitrate.Text = "—";
            TxtStatDropped.Text = "0";
            TxtStatHw.Text = "Decoder: Idle";
            TxtStatUsb.Text = st.IsConnected != 0 ? "USB Link: Connected (paused)" : "USB Link: Disconnected";
        }

        TxtStatPhone.Text = _phoneBatteryPct > 0
            ? $"Phone: {_phoneBatteryPct}% • {_phoneTempC:F1}°C" + (_phoneTempC >= 43 ? " (HOT!)" : "")
            : "Phone: —";
    }

    // ================= UI EVENT HANDLERS =================

    private async void OnStartClick(object sender, RoutedEventArgs e) => await StartStreamAsync();
    private void OnStopClick(object sender, RoutedEventArgs e) => StopStreamInternal("Camera stopped.");

    private void OnSwitchCameraClick(object sender, RoutedEventArgs e)
    {
        _currentFacing = _currentFacing == Protocol.CAMERA_BACK ? Protocol.CAMERA_FRONT : Protocol.CAMERA_BACK;
        _settings.CameraFacing = _currentFacing;
        _settings.Save();
        if (_isStreaming) EngineInterop.UsbCam_SendControl(Protocol.CTRL_SWITCH_CAMERA, _currentFacing);
    }

    private void OnStreamSettingChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressUiEvents) return;
        var mode = StreamPresets.PerfModes[Math.Max(0, CmbPerfMode.SelectedIndex)];
        TxtPerfDesc.Text = mode.Description;
        if (_isStreaming) _ = StartStreamAsync();
    }

    private void OnRequestKeyframeClick(object sender, RoutedEventArgs e)
    {
        if (_engineInitialized && _isStreaming) EngineInterop.UsbCam_RequestKeyframe();
    }

    private void OnCameraControlChanged(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents || !_engineInitialized) return;
        bool af = ChkAutofocus.IsChecked == true;
        _settings.Autofocus = af;
        _settings.Save();
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_AUTOFOCUS, af ? 1 : 0);
    }

    private void OnTriggerAfClick(object sender, RoutedEventArgs e)
    {
        if (_engineInitialized && _isStreaming) EngineInterop.UsbCam_SendControl(Protocol.CTRL_TRIGGER_AF, 1);
    }

    private void OnManualFocusChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_suppressUiEvents || !_engineInitialized || !_isStreaming) return;
        ChkAutofocus.IsChecked = false;
        int val = (int)SldFocus.Value;
        _settings.ManualFocus = val;
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_MANUAL_FOCUS, val);
    }

    private void OnExposureChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        int val = (int)SldExposure.Value;
        if (LblExposure != null) LblExposure.Text = $"EXPOSURE ({(val > 0 ? "+" : "")}{val})";
        if (_suppressUiEvents || !_engineInitialized || !_isStreaming) return;
        _settings.ExposureComp = val;
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_EXPOSURE_COMP, val);
    }

    private void OnWhiteBalanceChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressUiEvents || !_engineInitialized || !_isStreaming) return;
        _settings.WhiteBalance = CmbWhiteBalance.SelectedIndex;
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_WHITE_BALANCE, CmbWhiteBalance.SelectedIndex);
    }

    private void OnZoomChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        int val = (int)SldZoom.Value;
        if (LblZoom != null) LblZoom.Text = $"ZOOM ({val / 100.0:F1}×)";
        if (_suppressUiEvents || !_engineInitialized || !_isStreaming) return;
        _settings.ZoomHundredths = val;
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_ZOOM, val);
    }

    private void OnTorchChanged(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents || !_engineInitialized || !_isStreaming) return;
        EngineInterop.UsbCam_SendControl(Protocol.CTRL_FLASHLIGHT, ChkTorch.IsChecked == true ? 1 : 0);
    }

    private void OnTransformChanged(object sender, RoutedEventArgs e) => PushTransform();
    private void OnTransformChanged(object sender, RoutedPropertyChangedEventArgs<double> e) => PushTransform();
    private void OnTransformChanged(object sender, SelectionChangedEventArgs e) => PushTransform();

    private void PushTransform()
    {
        int bri = (int)(SldBrightness?.Value ?? 0);
        int con = (int)(SldContrast?.Value ?? 0);
        if (LblBrightness != null) LblBrightness.Text = $"BRIGHTNESS ({bri})";
        if (LblContrast != null) LblContrast.Text = $"CONTRAST ({con})";
        if (_suppressUiEvents || !_engineInitialized) return;

        bool fh = ChkFlipH.IsChecked == true;
        bool fv = ChkFlipV.IsChecked == true;
        int rot = StreamPresets.Rotations[Math.Max(0, CmbRotation.SelectedIndex)];
        _settings.FlipH = fh; _settings.FlipV = fv; _settings.RotationDeg = rot;
        _settings.Brightness = bri; _settings.Contrast = con;
        _settings.Save();
        EngineInterop.UsbCam_SetTransform(fh ? 1 : 0, fv ? 1 : 0, rot, bri, con);
    }

    private void OnLandscapeClick(object sender, RoutedEventArgs e) => CmbRotation.SelectedIndex = 0;
    private void OnPortraitClick(object sender, RoutedEventArgs e) => CmbRotation.SelectedIndex = 1;

    private void OnPreviewToggle(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents || PreviewImage == null) return;
        bool on = ChkPreviewEnabled.IsChecked == true;
        _settings.PreviewEnabled = on;
        _settings.Save();
        if (_engineInitialized) EngineInterop.UsbCam_SetPreviewEnabled(on ? 1 : 0);
        PreviewImage.Visibility = on ? Visibility.Visible : Visibility.Hidden;
        if (TxtFooterStatus != null)
            TxtFooterStatus.Text = on ? "Live preview enabled." : "Live preview disabled (virtual camera remains active at low CPU).";
    }

    private void OnFullscreenClick(object sender, RoutedEventArgs e)
    {
        if (_fullscreenWindow == null || !_fullscreenWindow.IsVisible)
        {
            _fullscreenWindow = new FullscreenPreviewWindow(PreviewImage.Source);
            _fullscreenWindow.Show();
        }
    }

    private void OnPreviewMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (e.ClickCount == 2) OnFullscreenClick(sender, e);
    }

    private void OnRegisterVCamClick(object sender, RoutedEventArgs e)
    {
        var dll = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "UsbCamStudioVCam.dll");
        if (NativeUvcDetector.RegisterVirtualCamera(dll, perUserOnly: true, out var err))
        {
            UpdateVCamStatus();
            MessageBox.Show("USB Cam Studio Virtual Camera registered successfully!\n\nRestart Streamlabs OBS or OBS Studio if it is already open.",
                "Virtual Camera", MessageBoxButton.OK, MessageBoxImage.Information);
        }
        else
        {
            MessageBox.Show($"Could not register virtual camera:\n{err}", "Virtual Camera",
                MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private async void OnInstallApkClick(object sender, RoutedEventArgs e)
    {
        if (_currentDevice == null || _currentDevice.State != AdbDeviceState.Device) return;
        var apk = AdbManager.LocateCompanionApk();
        if (apk == null)
        {
            MessageBox.Show("Android companion APK not found in the application folder.", "Install Companion App",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        var confirm = MessageBox.Show(
            $"Install USB Cam Studio companion app onto {_currentDevice.DisplayName}?\n\n" +
            $"APK: {apk}\n\n" +
            "This app only streams camera video over your local USB cable and requires your explicit permission.",
            "Confirm APK Installation", MessageBoxButton.YesNo, MessageBoxImage.Question);

        if (confirm != MessageBoxResult.Yes) return;

        BtnInstallApk.IsEnabled = false;
        TxtFooterStatus.Text = "Installing companion app on phone...";
        var (ok, msg) = await _adb.InstallCompanionApkAsync(_currentDevice.Serial, apk);
        TxtFooterStatus.Text = msg;
        MessageBox.Show(msg, "APK Installation", MessageBoxButton.OK, ok ? MessageBoxImage.Information : MessageBoxImage.Warning);
        await PollUsbDevicesAsync();
    }

    private async void OnRefreshUsbClick(object sender, RoutedEventArgs e) => await PollUsbDevicesAsync();

    private void OnPrefChanged(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents) return;
        _settings.AutoConnect = ChkAutoConnect.IsChecked == true;
        _settings.MinimizeToTray = ChkMinToTray.IsChecked == true;
        _settings.AutoResolutionFallback = ChkAutoFallback.IsChecked == true;
        _settings.Save();
    }

    private void OnOpenLogsClick(object sender, RoutedEventArgs e)
    {
        Directory.CreateDirectory(AppLogger.LogDirectory);
        Process.Start(new ProcessStartInfo("explorer.exe", AppLogger.LogDirectory) { UseShellExecute = true });
    }

    private void OnTroubleshootClick(object sender, RoutedEventArgs e)
    {
        MessageBox.Show(
            "USB Cam Studio Troubleshooting:\n\n" +
            "• Ensure you are using a USB DATA cable (some cables are charge-only).\n" +
            "• Enable Developer Options → USB Debugging on Android.\n" +
            "• On Xiaomi/Redmi/Realme/OnePlus, also enable 'USB debugging (Security settings)' if APK install fails.\n" +
            "• Change USB mode to 'File Transfer / MTP' if ADB does not see the device.\n" +
            "• If 'USB Cam Studio Virtual Camera' is missing in Streamlabs OBS, click 'Register VCam' and restart Streamlabs OBS.\n" +
            "• For high latency, switch to 'Ultra Low Latency' mode and 720p @ 60 FPS.",
            "Connection Troubleshooting", MessageBoxButton.OK, MessageBoxImage.Information);
    }

    private void OnResetSettingsClick(object sender, RoutedEventArgs e)
    {
        _settings.Reset();
        ApplySettingsToUi();
        PushTransform();
        TxtFooterStatus.Text = "Settings reset to defaults.";
    }

    private void OnHideToTrayClick(object sender, RoutedEventArgs e)
    {
        Hide();
        _trayIcon?.ShowBalloonTip(1500, "USB Cam Studio", "Running in background — virtual camera remains active.", ToolTipIcon.Info);
    }

    private void RestoreFromTray()
    {
        Show();
        WindowState = WindowState.Normal;
        Activate();
    }

    private void OnWindowStateChanged(object? sender, EventArgs e)
    {
        if (WindowState == WindowState.Minimized && _settings.MinimizeToTray)
        {
            Hide();
        }
    }

    private void OnWindowClosing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (!_exiting && _settings?.MinimizeToTray == true && _isStreaming)
        {
            e.Cancel = true;
            OnHideToTrayClick(this, new RoutedEventArgs());
            return;
        }
        Cleanup();
    }

    private void ExitApp()
    {
        _exiting = true;
        Close();
    }

    private void Cleanup()
    {
        _statsTimer?.Stop();
        _usbPollTimer?.Stop();
        _fullscreenWindow?.Close();
        if (_engineInitialized) EngineInterop.UsbCam_Shutdown();
        if (_trayIcon != null) { _trayIcon.Visible = false; _trayIcon.Dispose(); _trayIcon = null; }
    }
}
