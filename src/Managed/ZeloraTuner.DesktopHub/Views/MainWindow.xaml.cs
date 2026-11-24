using System.ComponentModel;
using System.IO;
using System.Windows;
using System.Windows.Markup;
using System.Windows.Media;
using ZeloraTuner.DesktopHub.Infrastructure;
using ZeloraTuner.DesktopHub.Services;
using ZeloraTuner.DesktopHub.ViewModels;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.Views;

public partial class MainWindow : Window
{
    private readonly AppServices _services;
    private readonly MainViewModel _viewModel;

    public MainWindow(AppServices services, MainViewModel viewModel)
    {
        _services = services;
        _viewModel = viewModel;
        InitializeComponent();
        DataContext = viewModel;
        ApplyLanguage();
        Loc.Instance.LanguageChanged += ApplyLanguage;
        viewModel.PropertyChanged += OnViewModelChanged;
        SourceInitialized += OnSourceInitialized;
        StateChanged += (_, _) => UpdateMaximized();
        UpdateConnectionDot();
    }

    public void BringToFront()
    {
        if (WindowState == WindowState.Minimized)
        {
            WindowState = WindowState.Normal;
        }
        Show();
        Activate();
        Topmost = true;
        Topmost = false;
        Focus();
    }

    private void OnSourceInitialized(object? sender, EventArgs e)
    {
        bool acrylic = WindowEffects.Apply(this);
        Root.Background = (Brush)FindResource(acrylic ? "WindowTintBrush" : "WindowSolidBrush");
        _services.Start(this);
    }

    private void ApplyLanguage() => Language = XmlLanguage.GetLanguage(Loc.Instance.Culture.IetfLanguageTag);

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(MainViewModel.IsConnected) or nameof(MainViewModel.IsStale))
        {
            UpdateConnectionDot();
        }
    }

    private void UpdateConnectionDot() =>
        ConnectionDot.Fill = (Brush)FindResource(_viewModel.IsConnected ? "GreenBrush" : _viewModel.IsStale ? "OrangeBrush" : "CriticalBrush");

    private void UpdateMaximized()
    {
        // WindowChrome windows overhang the screen by the resize border when maximized.
        Root.Margin = WindowState == WindowState.Maximized ? new Thickness(7) : new Thickness(0);
        MaximizeButton.Content = WindowState == WindowState.Maximized ? "" : "";
    }

    protected override void OnClosing(CancelEventArgs e)
    {
        if (_viewModel.Editor is { } editor && !editor.ConfirmLeave())
        {
            e.Cancel = true;
            return;
        }
        base.OnClosing(e);
    }

    /// <summary>
    /// Renders every page to PNG files (used by "--capture DIR" for visual checks / CI), then closes.
    /// </summary>
    public async Task CaptureAllPagesAsync(string directory)
    {
        Directory.CreateDirectory(directory);
        Root.Background = (Brush)FindResource("WindowSolidBrush");
        await Task.Delay(1500);
        foreach (NavItem item in _viewModel.Nav)
        {
            _viewModel.SelectedNav = item;
            await Task.Delay(300);
            if (item.Page == HubPage.LayoutEditor && _viewModel.Editor is { SelectedLayout: { Widgets.Count: > 0 } layout } editor)
            {
                editor.SelectedWidget = layout.Widgets[0];   // show the property panel in the capture
            }
            if (item.Page == HubPage.Benchmarks && _viewModel.CurrentPage is BenchmarksViewModel { BaselineChoices.Count: > 1 } bench)
            {
                bench.Baseline = bench.BaselineChoices[1];   // show the comparison table in the capture
            }
            await Task.Delay(1500);
            UpdateLayout();
            double dpi = VisualTreeHelper.GetDpi(this).PixelsPerInchX;
            var bitmap = new System.Windows.Media.Imaging.RenderTargetBitmap(
                (int)(Root.ActualWidth * dpi / 96), (int)(Root.ActualHeight * dpi / 96), dpi, dpi, PixelFormats.Pbgra32);
            bitmap.Render(Root);
            var encoder = new System.Windows.Media.Imaging.PngBitmapEncoder();
            encoder.Frames.Add(System.Windows.Media.Imaging.BitmapFrame.Create(bitmap));
            await using FileStream file = File.Create(Path.Combine(directory, $"{(int)item.Page}_{item.Page}.png"));
            encoder.Save(file);
        }
        Close();
    }

    private void OnMinimize(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    private void OnMaximize(object sender, RoutedEventArgs e) =>
        WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;

    private void OnClose(object sender, RoutedEventArgs e) => Close();
}
