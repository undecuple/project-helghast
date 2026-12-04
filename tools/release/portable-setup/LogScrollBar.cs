// SPDX-License-Identifier: MIT

using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

internal sealed class LogScrollBar : Control
{
    private const int EmLineScroll = 0x00B6, EmGetLineCount = 0x00BA, EmGetFirstVisibleLine = 0x00CE;
    private readonly TextBox log;
    private readonly Color edge, accent;
    private int dragOffset = -1, wheelRemainder;

    internal LogScrollBar(TextBox log, Color background, Color edge, Color accent)
    {
        this.log = log;
        this.edge = edge;
        this.accent = accent;
        BackColor = background;
        AccessibleRole = AccessibleRole.ScrollBar;
        Width = 20;
        SetStyle(ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        log.TextChanged += delegate { Invalidate(); };
        log.Resize += delegate { Invalidate(); };
        log.KeyUp += delegate { Invalidate(); };
        log.MouseUp += delegate { Invalidate(); };
        log.MouseWheel += delegate(object sender, MouseEventArgs e)
        {
            Wheel(e.Delta);
            var handled = e as HandledMouseEventArgs;
            if (handled != null) handled.Handled = true;
        };
    }

    private int ArrowHeight { get { return Math.Min(Width, Height / 2); } }
    private int VisibleLines { get { return Math.Max(1, (log.ClientSize.Height - 2) / Math.Max(1, log.Font.Height)); } }
    private int LineCount { get { return log.IsHandleCreated ? ReadEdit(EmGetLineCount) : 1; } }
    private int FirstLine { get { return log.IsHandleCreated ? Math.Max(0, ReadEdit(EmGetFirstVisibleLine)) : 0; } }
    private int MaxFirst { get { return Math.Max(0, LineCount - VisibleLines); } }
    private int ReadEdit(int message) { return SendMessage(log.Handle, message, IntPtr.Zero, IntPtr.Zero).ToInt32(); }

    private Rectangle Thumb()
    {
        int track = Math.Max(0, Height - 2 * ArrowHeight);
        int size = Math.Min(track, Math.Max(14, track * Math.Min(VisibleLines, LineCount) / Math.Max(1, LineCount)));
        int offset = (int)((long)(track - size) * Math.Min(FirstLine, MaxFirst) / Math.Max(1, MaxFirst));
        return new Rectangle(3, ArrowHeight + offset, Math.Max(1, Width - 6), size);
    }

    private void ScrollBy(int lines)
    {
        if (log.IsHandleCreated)
            SendMessage(log.Handle, EmLineScroll, IntPtr.Zero, new IntPtr(lines));
        Invalidate();
    }

    private void Wheel(int delta)
    {
        int lines = SystemInformation.MouseWheelScrollLines;
        if (lines < 0) lines = VisibleLines;
        wheelRemainder += delta;
        ScrollBy(-(wheelRemainder / 120) * lines);
        wheelRemainder %= 120;
    }

    protected override void OnMouseWheel(MouseEventArgs e) { Wheel(e.Delta); }

    protected override bool IsInputKey(Keys keyData)
    {
        var key = keyData & Keys.KeyCode;
        return key == Keys.Up || key == Keys.Down || key == Keys.PageUp || key == Keys.PageDown ||
            key == Keys.Home || key == Keys.End || base.IsInputKey(keyData);
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        switch (e.KeyCode)
        {
            case Keys.Up: ScrollBy(-1); break;
            case Keys.Down: ScrollBy(1); break;
            case Keys.PageUp: ScrollBy(-VisibleLines); break;
            case Keys.PageDown: ScrollBy(VisibleLines); break;
            case Keys.Home: ScrollBy(-FirstLine); break;
            case Keys.End: ScrollBy(MaxFirst - FirstLine); break;
            default: return;
        }
        e.Handled = true;
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        if (e.Button != MouseButtons.Left || MaxFirst == 0) return;
        var thumb = Thumb();
        if (e.Y < ArrowHeight) ScrollBy(-1);
        else if (e.Y >= Height - ArrowHeight) ScrollBy(1);
        else if (e.Y < thumb.Top) ScrollBy(-VisibleLines);
        else if (e.Y >= thumb.Bottom) ScrollBy(VisibleLines);
        else
        {
            dragOffset = e.Y - thumb.Top;
            Capture = true;
        }
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (dragOffset < 0) return;
        int travel = Height - 2 * ArrowHeight - Thumb().Height;
        if (travel <= 0) return;
        int position = Math.Max(0, Math.Min(travel, e.Y - ArrowHeight - dragOffset));
        int target = (int)((long)position * MaxFirst / travel);
        ScrollBy(target - FirstLine);
    }

    protected override void OnMouseCaptureChanged(EventArgs e)
    {
        base.OnMouseCaptureChanged(e);
        if (!Capture) dragOffset = -1;
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (e.Button == MouseButtons.Left) Capture = false;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        if (Width < 7 || Height < 3) return;
        bool scrollable = MaxFirst > 0;
        using (var outline = new Pen(edge))
        using (var fill = new SolidBrush(scrollable ? accent : edge))
        {
            e.Graphics.DrawRectangle(outline, 0, 0, Width - 1, Height - 1);
            int x = Width / 2, top = ArrowHeight / 2, bottom = Height - top - 1;
            if (scrollable) e.Graphics.FillRectangle(fill, Thumb());
            if (top >= 4)
            {
                e.Graphics.FillPolygon(fill, new[] { new Point(x, top - 3), new Point(x - 4, top + 2), new Point(x + 4, top + 2) });
                e.Graphics.FillPolygon(fill, new[] { new Point(x, bottom + 3), new Point(x - 4, bottom - 2), new Point(x + 4, bottom - 2) });
            }
        }
    }

    [DllImport("user32.dll", ExactSpelling = true, EntryPoint = "SendMessageW")]
    private static extern IntPtr SendMessage(IntPtr window, int message, IntPtr wParam, IntPtr lParam);
}
