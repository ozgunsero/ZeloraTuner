using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using ZeloraTuner.Core.Hotkeys;
using ZeloraTuner.DesktopHub.ViewModels;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.Views;

public partial class HotkeysView : UserControl
{
    public HotkeysView()
    {
        InitializeComponent();
    }

    private void OnGestureFocus(object sender, KeyboardFocusChangedEventArgs e)
    {
        if (sender is TextBox box && DataContext is HotkeysViewModel vm)
        {
            vm.BeginRecording();   // release global hotkeys so their keys can be recorded
            box.Text = Loc.Get("Hotkey_Recording");
        }
    }

    private void OnGestureBlur(object sender, KeyboardFocusChangedEventArgs e)
    {
        if (sender is TextBox box && DataContext is HotkeysViewModel vm)
        {
            vm.EndRecording();
            BindingOperations.GetBindingExpression(box, TextBox.TextProperty)?.UpdateTarget();
        }
    }

    private void OnGesturePreviewKeyDown(object sender, KeyEventArgs e)
    {
        e.Handled = true;
        if (sender is not TextBox { Tag: HotkeyItem item } box || DataContext is not HotkeysViewModel vm)
        {
            return;
        }
        Key key = e.Key == Key.System ? e.SystemKey : e.Key;
        ModifierKeys mods = Keyboard.Modifiers;
        if (key == Key.Escape || key == Key.Tab)
        {
            Keyboard.ClearFocus();
            FocusManager.SetFocusedElement(FocusManager.GetFocusScope(box), null);
            return;
        }
        if ((key == Key.Back || key == Key.Delete) && mods == ModifierKeys.None)
        {
            vm.SetGesture(item, string.Empty);
            box.Text = string.Empty;
            return;
        }
        if (key is Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin)
        {
            box.Text = new HotkeyGesture(ToModifiers(mods), 0x41).ToString()[..^1] + "…";
            return;
        }
        uint vk = (uint)KeyInterop.VirtualKeyFromKey(key);
        if (!HotkeyGesture.IsSupportedKey(vk))
        {
            return;
        }
        string gesture = new HotkeyGesture(ToModifiers(mods), vk).ToString();
        vm.SetGesture(item, gesture);
        box.Text = gesture;
    }

    private static HotkeyModifiers ToModifiers(ModifierKeys mods)
    {
        HotkeyModifiers result = HotkeyModifiers.None;
        if (mods.HasFlag(ModifierKeys.Control)) result |= HotkeyModifiers.Control;
        if (mods.HasFlag(ModifierKeys.Alt)) result |= HotkeyModifiers.Alt;
        if (mods.HasFlag(ModifierKeys.Shift)) result |= HotkeyModifiers.Shift;
        if (mods.HasFlag(ModifierKeys.Windows)) result |= HotkeyModifiers.Win;
        return result;
    }
}
