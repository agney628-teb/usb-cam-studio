using System.Threading;
using System.Windows;
using UsbCamStudio.Services;

namespace UsbCamStudio;

public partial class App : System.Windows.Application
{
    private static Mutex? _singleInstanceMutex;

    protected override void OnStartup(StartupEventArgs e)
    {
        _singleInstanceMutex = new Mutex(true, @"Local\UsbCamStudio_SingleInstance_v1", out bool isFirstInstance);
        if (!isFirstInstance)
        {
            System.Windows.MessageBox.Show(
                "USB Cam Studio is already running.\nCheck the system tray if the window is minimized.",
                "USB Cam Studio",
                MessageBoxButton.OK,
                MessageBoxImage.Information);
            Shutdown();
            return;
        }

        AppLogger.Info("USB Cam Studio starting...");
        DispatcherUnhandledException += (_, args) =>
        {
            AppLogger.Error("Unhandled UI exception", args.Exception);
            var detail = args.Exception.InnerException?.Message ?? args.Exception.Message;
            System.Windows.MessageBox.Show(
                $"An unexpected error occurred:\n{detail}",
                "USB Cam Studio",
                MessageBoxButton.OK,
                MessageBoxImage.Warning);
            args.Handled = true;
        };
        base.OnStartup(e);
    }

    protected override void OnExit(ExitEventArgs e)
    {
        AppLogger.Info("USB Cam Studio exiting.");
        try
        {
            _singleInstanceMutex?.ReleaseMutex();
            _singleInstanceMutex?.Dispose();
        }
        catch { }
        base.OnExit(e);
    }
}
