using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using ZeloraTuner.DesktopHub.ViewModels;

namespace ZeloraTuner.DesktopHub.Views;

public partial class LayoutEditorView : UserControl
{
    public LayoutEditorView()
    {
        InitializeComponent();
        Canvas.EditCommitted += () => (DataContext as LayoutEditorViewModel)?.CommitNow();
        PreviewKeyDown += OnPreviewKeyDown;
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (DataContext is not LayoutEditorViewModel vm || Keyboard.FocusedElement is TextBox)
        {
            return;
        }
        bool ctrl = Keyboard.Modifiers.HasFlag(ModifierKeys.Control);
        if (e.Key == Key.Delete && vm.HasSelection)
        {
            vm.DeleteWidget();
            e.Handled = true;
        }
        else if (ctrl && e.Key == Key.Z && vm.UndoCommand.CanExecute(null))
        {
            vm.UndoCommand.Execute(null);
            e.Handled = true;
        }
        else if (ctrl && e.Key == Key.Y && vm.RedoCommand.CanExecute(null))
        {
            vm.RedoCommand.Execute(null);
            e.Handled = true;
        }
        else if (ctrl && e.Key == Key.S && vm.SaveCommand.CanExecute(null))
        {
            vm.SaveCommand.Execute(null);
            e.Handled = true;
        }
        else if (ctrl && e.Key == Key.D && vm.DuplicateWidgetCommand.CanExecute(null))
        {
            vm.DuplicateWidgetCommand.Execute(null);
            e.Handled = true;
        }
    }
}
