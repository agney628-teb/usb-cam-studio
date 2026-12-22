using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace UsbCamStudio.Views;

public partial class FullscreenPreviewWindow : Window
{
    public FullscreenPreviewWindow(ImageSource? source)
    {
        InitializeComponent();
        PreviewImage.Source = source;
        MouseDoubleClick += (_, _) => Close();
    }

    public void UpdateSource(ImageSource? source) => PreviewImage.Source = source;

    private void OnKeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape || e.Key == Key.F11) Close();
    }
}
