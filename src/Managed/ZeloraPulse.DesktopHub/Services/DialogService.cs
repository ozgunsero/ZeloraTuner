using System.Windows.Input;
using ZeloraPulse.Core.Common;
using ZeloraPulse.DesktopHub.Infrastructure;

namespace ZeloraPulse.DesktopHub.Services;

/// <summary>
/// In-window modal host: the main window dims everything behind <see cref="Current"/> and shows it centred
/// (Esc, the close button or a click on the backdrop closes it). One dialog at a time.
/// </summary>
public sealed class DialogService : ObservableObject
{
    public DialogService()
    {
        CloseCommand = new RelayCommand(Close);
    }

    /// <summary>The dialog's view model (rendered through a DataTemplate), or null when no dialog is open.</summary>
    public object? Current { get; private set => SetProperty(ref field, value); }

    public ICommand CloseCommand { get; }

    public void Show(object dialog) => Current = dialog;

    public void Close() => Current = null;
}
