// SPDX-License-Identifier: MIT

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;

internal sealed partial class SetupWindow : Form
{
    private const int DwmUseImmersiveDarkMode = 20;
    private const int DwmWindowCornerPreference = 33;
    private const int DwmCaptionColor = 35;
    private const int DwmTextColor = 36;
    private const int DwmRoundCorners = 2;
    private const int CompactBannerHeight = 205;
    private const int MaxBannerHeight = 450;
    private const int CompactClientHeight = 820;
    private const int ConsoleSpace = 96;
    private const int SectionSpacing = 12;
    private const int SectionHeadingSpacing = 8;
    private const int SectionHeadingHeight = 44;

    private static readonly Color Background = Color.FromArgb(15, 9, 9);
    private static readonly Color Surface = Color.FromArgb(31, 15, 14);
    private static readonly Color Ink = Color.FromArgb(250, 244, 240);
    private static readonly Color Muted = Color.FromArgb(194, 174, 168);
    private static readonly Color InactiveBorder = Color.FromArgb(130, 49, 41);
    private static readonly Color Red = Color.FromArgb(255, 63, 52);
    private static readonly Color Primary = Color.FromArgb(185, 26, 18);
    private static readonly Color Hover = Color.FromArgb(56, 20, 17);
    private static readonly Color Pressed = Color.FromArgb(77, 24, 20);
    private static readonly Dictionary<string, string> Phases = new Dictionary<string, string>
    {
        { "check", "Game file checks" }, { "load", "EBOOT" }, { "inventory", "SPU inventory" },
        { "ppu-lift", "PPU translation" }, { "spu-lift", "SPU translation" },
        { "configure", "CMake configuration" }, { "compile", "Ninja compilation" },
        { "stamp", "Finalizing the build" }, { "shaders", "Shader preparation" }
    };
    private static readonly Regex ProgressLine = new Regex(@"^PROGRESS step=(\d+/\d+) name=(\S+).*\bpct=([\d.]+)");

    private readonly string root, prefix, dataDir, logFile;
    private readonly JavaScriptSerializer json = new JavaScriptSerializer();
    private readonly Dictionary<Control, string> labels = new Dictionary<Control, string>();
    private readonly TextBox dump = new TextBox(), update = new TextBox(), eboot = new TextBox();
    private readonly TextBox output = new TextBox();
    private readonly Button languagePicker;
    private readonly ToolStripDropDownMenu languageMenu;
    private readonly LanguageCatalog[] languages;
    private readonly Label status = new Label { AutoEllipsis = true, Dock = DockStyle.Fill };
    private readonly Label setupCaption = new Label { AutoSize = true, Anchor = AnchorStyles.Left, ForeColor = Muted };
    private readonly SetupProgress progress = new SetupProgress { Dock = DockStyle.Fill, Height = 16 };
    private readonly Bitmap headerImage;
    private readonly LogScrollBar logScroll;
    private readonly TableLayoutPanel page = new TableLayoutPanel();
    private readonly TableLayoutPanel inputs = new TableLayoutPanel();
    private readonly CheckBox compilationToggle;
    private readonly Button build, cancel, save;
    private readonly CheckBox shaderWarmup, cleanIntermediates;
    private LanguageCatalog language;
    private string stopFile, phase;
    private bool running, stopping;

    [STAThread]
    private static void Main() { RunWindow(root => new SetupWindow(root)); }

    internal static void RunWindow(Func<string, SetupWindow> create)
    {
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        string root = Path.GetDirectoryName(typeof(SetupWindow).Assembly.Location);
        string mutexName;
        using (var hash = SHA256.Create())
            mutexName = "ProjectHelghastSetup-" + BitConverter.ToString(hash.ComputeHash(Encoding.UTF8.GetBytes(root.ToUpperInvariant())));
        using (var instance = new Mutex(false, mutexName))
        using (var reopen = new EventWaitHandle(false, EventResetMode.AutoReset, mutexName + "-reopen"))
        {
            if (!WaitForInstance(instance, 0))
            {
                reopen.Set();
                if (!WaitForInstance(instance, 3500)) return;
            }
            try
            {
                using (var window = create(root))
                {
                    RegisteredWaitHandle listener = null;
                    window.Shown += delegate
                    {
                        listener = ThreadPool.RegisterWaitForSingleObject(reopen, (state, timedOut) =>
                        {
                            try { window.BeginInvoke((Action)window.HandleReopen); }
                            catch (InvalidOperationException) { }
                        }, null, Timeout.Infinite, false);
                    };
                    try { Application.Run(window); }
                    finally { if (listener != null) listener.Unregister(null); }
                }
            }
            finally { instance.ReleaseMutex(); }
        }
    }

    private static bool WaitForInstance(Mutex instance, int milliseconds)
    {
        try { return instance.WaitOne(milliseconds); }
        catch (AbandonedMutexException) { return true; }
    }

    private void HandleReopen()
    {
        if (!running)
        {
            Close();
            return;
        }
        WindowState = FormWindowState.Normal;
        Activate();
        SetStatus(stopFile == null ? "Wait for the current operation to finish." : "Cancel the build before reopening setup.");
    }

    internal SetupWindow(string portableRoot)
    {
        root = portableRoot;
        prefix = root.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar) + Path.DirectorySeparatorChar;
        dataDir = Path.Combine(root, "helghast-setup");
        logFile = Path.Combine(dataDir, "first-run.log");
        using (var stream = typeof(SetupWindow).Assembly.GetManifestResourceStream("Helghast.Setup.Header.png"))
        using (var image = Image.FromStream(stream))
            headerImage = new Bitmap(image);
        Icon = System.Drawing.Icon.ExtractAssociatedIcon(typeof(SetupWindow).Assembly.Location);

        Font = new Font("Segoe UI", 10);
        BackColor = Background;
        ForeColor = Ink;
        StartPosition = FormStartPosition.CenterScreen;
        MinimumSize = new Size(790, 930);
        Size = new Size(900, 965);
        AutoScaleMode = AutoScaleMode.Font;
        page.ColumnCount = 1;
        page.RowCount = 5;
        page.Dock = DockStyle.Fill;
        page.Padding = new Padding(16);
        for (int i = 0; i < 3; i++) page.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        page.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        page.RowStyles.Add(new RowStyle(SizeType.Absolute, 25));
        Controls.Add(page);

        languages = LanguageCatalog.LoadAll(Path.Combine(dataDir, "locales"));
        languageMenu = new ToolStripDropDownMenu { ShowImageMargin = false, ShowCheckMargin = false,
            BackColor = Surface, ForeColor = Ink, Renderer = new ToolStripProfessionalRenderer(new MenuColors()) };
        languagePicker = Button("", () =>
        {
            languageMenu.MinimumSize = new Size(languagePicker.Width, 0);
            languageMenu.Show(languagePicker, new Point(0, languagePicker.Height));
        });
        languagePicker.MinimumSize = new Size(145, 35);
        languagePicker.AccessibleRole = AccessibleRole.ButtonDropDown;
        foreach (var item in languages)
        {
            var option = new ToolStripMenuItem(item.ToString()) { ForeColor = Ink, Padding = new Padding(9, 5, 9, 5) };
            var selection = item;
            option.Click += delegate
            {
                language = selection;
                ApplyLanguage();
                TryAction(SaveSettings);
            };
            languageMenu.Items.Add(option);
        }
        page.Controls.Add(MakeHeader(), 0, 0);

        inputs.ColumnCount = 3;
        inputs.RowCount = 3;
        inputs.AutoSize = true;
        inputs.Dock = DockStyle.Top;
        inputs.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        inputs.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        inputs.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        AddInput(0, dump, "Disc copy", Button("Folder…", () => SelectFolder(dump)),
            Button("ISO…", () => SelectFile(dump, "ISO (*.iso)|*.iso")));
        AddInput(1, update, "Killzone 3 PS3 patch (1.14)", Button("Folder…", () => SelectFolder(update)));
        AddInput(2, eboot, "EBOOT.elf", Button("File…", () => SelectFile(eboot, "ELF (*.elf)|*.elf|*.*|*.*")));
        var pathsBody = new TableLayoutPanel { ColumnCount = 1, AutoSize = true, Dock = DockStyle.Top, Margin = Padding.Empty };
        pathsBody.Controls.Add(inputs, 0, 0);

        var note = new Label { AutoSize = true, Margin = new Padding(3, 8, 3, 8),
            MaximumSize = new Size(730, 0), ForeColor = Muted };
        Translate(note, "The patch folder contains PARAM.SFO and USRDIR. EBOOT.elf is usually inside USRDIR.");
        var pathActions = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Top, Margin = Padding.Empty };
        save = Button("Save paths", () => { SaveSettings(); SetStatus("Paths saved."); QueueInputCheck(); });
        pathActions.Controls.AddRange(new Control[] { save, note });
        pathsBody.Controls.Add(pathActions, 0, 1);
        page.Controls.Add(CreateSection("Game paths", pathsBody, false), 0, 1);

        var options = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Top, FlowDirection = FlowDirection.TopDown,
            WrapContents = false, Padding = new Padding(0, 4, 0, 5) };
        shaderWarmup = BuildChoice("Prepare shaders");
        cleanIntermediates = BuildChoice("Delete build helpers (keeping them can speed up the next build)");
        options.Controls.AddRange(new Control[] { shaderWarmup, cleanIntermediates });
        page.Controls.Add(CreateSection("Build options", options, false), 0, 2);
        var controls = new TableLayoutPanel { ColumnCount = 1, RowCount = 2, AutoSize = true, Dock = DockStyle.Top };
        var actions = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Top };
        build = Button("Build", async () => await StartBuild());
        build.BackColor = Primary;
        build.FlatAppearance.MouseOverBackColor = Color.FromArgb(210, 28, 20);
        build.FlatAppearance.MouseDownBackColor = Color.FromArgb(150, 18, 12);
        cancel = Button("Cancel build", RequestStop);
        cancel.Enabled = false;
        actions.Controls.AddRange(new Control[] { build, cancel, Button("Open log", OpenLog) });
        controls.Controls.Add(actions, 0, 0);
        controls.Controls.Add(progress, 0, 1);

        output.Dock = DockStyle.Fill;
        output.Multiline = true;
        output.ReadOnly = true;
        output.ScrollBars = ScrollBars.None;
        output.Font = new Font("Consolas", 10);
        StyleTextBox(output);
        var logPanel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 1 };
        logPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        logPanel.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        output.Margin = Padding.Empty;
        logScroll = new LogScrollBar(output, Surface, Red, Red) { Margin = Padding.Empty, Dock = DockStyle.Fill };
        logPanel.Controls.Add(output, 0, 0);
        logPanel.Controls.Add(logScroll, 1, 0);
        var compilationBody = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2, Margin = Padding.Empty };
        compilationBody.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        compilationBody.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        compilationBody.Controls.Add(controls, 0, 0);
        compilationBody.Controls.Add(logPanel, 0, 1);
        var compilation = CreateSection("Build and console", compilationBody, true);
        compilationToggle = (CheckBox)compilation.GetControlFromPosition(0, 0);
        page.Controls.Add(compilation, 0, 3);
        page.Controls.Add(status, 0, 4);

        LoadSettings();
        ApplyLanguage();
        InitializeInputCheck();
        FormClosing += delegate(object sender, FormClosingEventArgs e)
        {
            if (!running) return;
            e.Cancel = true;
            if (!stopping)
                SetStatus(stopFile == null ? "Wait for the current operation to finish." : "Cancel the build before closing setup.");
        };
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        if (SystemInformation.HighContrast) return;
        SetFrameAttribute(DwmUseImmersiveDarkMode, 1);
        SetFrameAttribute(DwmWindowCornerPreference, DwmRoundCorners);
        SetFrameAttribute(DwmCaptionColor, ColorTranslator.ToWin32(Background));
        SetFrameAttribute(DwmTextColor, ColorTranslator.ToWin32(Ink));
    }

    private void SetFrameAttribute(int attribute, int value)
    {
        // Older versions of Windows keep their default frame for unsupported attributes.
        DwmSetWindowAttribute(Handle, attribute, ref value, sizeof(int));
    }

    [DllImport("dwmapi.dll", ExactSpelling = true)]
    private static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            if (headerImage != null) headerImage.Dispose();
            if (languageMenu != null) languageMenu.Dispose();
            inputCheckTimer.Dispose();
        }
        base.Dispose(disposing);
    }

    private sealed class MenuColors : ProfessionalColorTable
    {
        public override Color ToolStripDropDownBackground { get { return Surface; } }
        public override Color MenuBorder { get { return Red; } }
        public override Color MenuItemBorder { get { return Red; } }
        public override Color MenuItemSelected { get { return Primary; } }
        public override Color MenuItemSelectedGradientBegin { get { return Primary; } }
        public override Color MenuItemSelectedGradientEnd { get { return Primary; } }
    }

    private TableLayoutPanel MakeHeader()
    {
        var header = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2, RowCount = 2,
            Margin = new Padding(0, 0, 0, 10) };
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        var picture = new PictureBox { Image = headerImage, SizeMode = PictureBoxSizeMode.Zoom, Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 8) };
        var bannerRow = new RowStyle(SizeType.Absolute, CompactBannerHeight + picture.Margin.Vertical);
        header.RowStyles.Add(bannerRow);
        bool resizePending = false;
        EventHandler resizeBanner = delegate
        {
            if (resizePending || !IsHandleCreated || Disposing) return;
            resizePending = true;
            // Use the final width after the nested layout panels finish resizing.
            BeginInvoke((Action)delegate
            {
                resizePending = false;
                if (Disposing || IsDisposed || picture.Width <= 0) return;
                int extraHeight = Math.Max(0, ClientSize.Height - CompactClientHeight);
                int extraOnTallWindows = Math.Max(0, ClientSize.Height - 940);
                int limit = Math.Min(MaxBannerHeight, CompactBannerHeight + extraHeight / 2 + extraOnTallWindows);
                var compilation = (TableLayoutPanel)page.GetControlFromPosition(0, 3);
                int[] rows = page.GetRowHeights();
                int currentHeight = Math.Max(0, (int)bannerRow.Height - picture.Margin.Vertical);
                int available = currentHeight + rows[3] - compilation.Margin.Vertical -
                    compilationToggle.Height - compilationToggle.Margin.Vertical;
                if (compilationToggle.Checked)
                {
                    var body = (TableLayoutPanel)compilation.GetControlFromPosition(0, 1);
                    var actions = body.GetControlFromPosition(0, 0);
                    var console = body.GetControlFromPosition(0, 1);
                    available -= actions.Height + actions.Margin.Vertical +
                        body.Margin.Vertical + console.Margin.Vertical + ConsoleSpace;
                }
                // Give the larger banner only the space left over after the current layout.
                limit = Math.Min(limit, Math.Max(CompactBannerHeight, available));
                int height = Math.Min(limit, picture.Width * headerImage.Height / headerImage.Width);
                int rowHeight = height + picture.Margin.Vertical;
                if (height > 0 && bannerRow.Height != rowHeight) bannerRow.Height = rowHeight;
            });
        };
        picture.Resize += resizeBanner;
        ClientSizeChanged += resizeBanner;
        Shown += resizeBanner;
        page.Layout += delegate { resizeBanner(this, EventArgs.Empty); };
        header.Controls.Add(picture, 0, 0);
        header.SetColumnSpan(picture, 2);
        header.Controls.Add(setupCaption, 0, 1);
        header.Controls.Add(languagePicker, 1, 1);
        return header;
    }

    private void AddInput(int row, TextBox field, string message, params Control[] buttons)
    {
        var label = new Label { AutoSize = true, Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft };
        Translate(label, message);
        field.Dock = DockStyle.Fill;
        field.Margin = new Padding(3, 6, 3, 3);
        StyleTextBox(field);
        var actions = new FlowLayoutPanel { AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Dock = DockStyle.Left, WrapContents = false, Margin = Padding.Empty };
        actions.Controls.AddRange(buttons);
        inputs.Controls.Add(label, 0, row);
        inputs.Controls.Add(field, 1, row);
        inputs.Controls.Add(actions, 2, row);
    }

    private TableLayoutPanel CreateSection(string message, Control body, bool fill)
    {
        var section = new TableLayoutPanel { ColumnCount = 1, RowCount = 2, Dock = fill ? DockStyle.Fill : DockStyle.Top,
            AutoSize = !fill, Margin = new Padding(0, 0, 0, SectionSpacing) };
        section.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        section.RowStyles.Add(new RowStyle(fill ? SizeType.Percent : SizeType.AutoSize, 100));
        var header = new CheckBox
        {
            Appearance = Appearance.Button, Checked = true, AutoSize = true, AutoCheck = true, Dock = DockStyle.Fill,
            FlatStyle = FlatStyle.Flat, BackColor = Surface, ForeColor = Ink, UseVisualStyleBackColor = false,
            TextAlign = ContentAlignment.MiddleLeft, Padding = new Padding(9, 5, 32, 5),
            MinimumSize = new Size(0, SectionHeadingHeight), Margin = new Padding(0, 0, 0, SectionHeadingSpacing)
        };
        header.FlatAppearance.BorderColor = Red;
        header.FlatAppearance.CheckedBackColor = Surface;
        header.FlatAppearance.MouseOverBackColor = Hover;
        header.FlatAppearance.MouseDownBackColor = Pressed;
        Translate(header, message);
        header.Paint += delegate(object sender, PaintEventArgs args)
        {
            int x = header.ClientSize.Width - header.Padding.Right / 2;
            int y = header.ClientSize.Height / 2;
            int direction = header.Checked ? -1 : 1;
            using (var pen = new Pen(Red, 2))
                args.Graphics.DrawLines(pen, new[] { new Point(x - 4, y - 2 * direction),
                    new Point(x, y + 2 * direction), new Point(x + 4, y - 2 * direction) });
        };
        header.CheckedChanged += delegate { body.Visible = header.Checked; };
        section.Controls.Add(header, 0, 0);
        section.Controls.Add(body, 0, 1);
        return section;
    }

    private CheckBox BuildChoice(string message)
    {
        var option = new HelghastCheckBox { AutoSize = true, Margin = new Padding(3, 3, 12, 4) };
        Translate(option, message);
        return option;
    }

    private Button Button(string message, Action action)
    {
        var button = new SetupButton { AutoSize = true, MinimumSize = new Size(0, 30), FlatStyle = FlatStyle.Flat,
            BackColor = Surface, ForeColor = Ink, UseVisualStyleBackColor = false, Padding = new Padding(7, 0, 7, 0) };
        button.FlatAppearance.BorderColor = Red;
        button.FlatAppearance.MouseOverBackColor = Hover;
        button.FlatAppearance.MouseDownBackColor = Pressed;
        Translate(button, message);
        button.Click += delegate { TryAction(action); };
        return button;
    }

    private sealed class HelghastCheckBox : CheckBox
    {
        private int BoxSize { get { return Math.Max(25, Font.Height + 8); } }

        public override Size GetPreferredSize(Size proposedSize)
        {
            var text = TextRenderer.MeasureText(Text, Font);
            return new Size(BoxSize + 10 + text.Width, Math.Max(BoxSize, text.Height) + 4);
        }

        protected override void OnCheckedChanged(EventArgs e)
        {
            base.OnCheckedChanged(e);
            Invalidate();
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var box = new Rectangle(1, (Height - BoxSize) / 2, BoxSize - 1, BoxSize - 1);
            var text = new Rectangle(BoxSize + 10, 0, Math.Max(0, Width - BoxSize - 10), Height);
            e.Graphics.Clear(Background);
            using (var fill = new SolidBrush(Surface))
            using (var outline = new Pen(Enabled ? Red : InactiveBorder))
            {
                e.Graphics.FillRectangle(fill, box);
                e.Graphics.DrawRectangle(outline, box);
            }
            if (Checked)
            {
                using (var check = new Pen(Enabled ? Red : Muted, 2.5f))
                {
                    var inner = Rectangle.Inflate(box, -6, -6);
                    e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
                    e.Graphics.DrawLines(check, new[] { new Point(inner.Left, inner.Top + inner.Height / 2),
                        new Point(inner.Left + inner.Width / 3, inner.Bottom), new Point(inner.Right, inner.Top) });
                }
            }
            TextRenderer.DrawText(e.Graphics, Text, Font, text, Enabled ? Ink : Muted, TextFormatFlags.VerticalCenter);
            if (Focused && ShowFocusCues) ControlPaint.DrawFocusRectangle(e.Graphics, box, Red, Background);
        }
    }

    private sealed class SetupButton : Button
    {
        protected override void OnPaint(PaintEventArgs e)
        {
            if (Enabled) { base.OnPaint(e); return; }
            e.Graphics.Clear(Surface);
            using (var outline = new Pen(InactiveBorder))
                e.Graphics.DrawRectangle(outline, 0, 0, Width - 1, Height - 1);
            TextRenderer.DrawText(e.Graphics, Text, Font, ClientRectangle, Muted,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }
    }

    private static void StyleTextBox(TextBox field)
    {
        field.BackColor = Surface;
        field.ForeColor = Ink;
        field.BorderStyle = BorderStyle.FixedSingle;
    }

    private sealed class SetupProgress : ProgressBar
    {
        internal SetupProgress() { SetStyle(ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer, true); }

        public new int Value
        {
            get { return base.Value; }
            set { base.Value = value; Invalidate(); }
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            using (var track = new SolidBrush(Surface))
            using (var stripe = new SolidBrush(Red))
            using (var border = new Pen(Red))
            {
                int width = ClientSize.Width, height = ClientSize.Height;
                if (width < 3 || height < 3) return;
                e.Graphics.FillRectangle(track, ClientRectangle);
                int filled = (width - 2) * Value / Maximum;
                if (filled > 0)
                {
                    var clip = e.Graphics.Save();
                    e.Graphics.SetClip(new Rectangle(1, 1, filled, height - 2), CombineMode.Intersect);
                    for (int x = -height; x < filled + 1; x += height)
                        e.Graphics.FillPolygon(stripe, new[] { new Point(x + height - 2, 1), new Point(x + height * 3 / 2 - 2, 1),
                            new Point(x + height / 2, height - 1), new Point(x, height - 1) });
                    e.Graphics.Restore(clip);
                }
                e.Graphics.DrawRectangle(border, 0, 0, width - 1, height - 1);
            }
        }
    }

    private void SelectFolder(TextBox field)
    {
        string path = FolderPicker.Show(Handle, Directory.Exists(field.Text) ? field.Text : root, T("Select a folder"));
        if (path == null) return;
        field.Text = path;
        SaveSettings();
    }

    private void SelectFile(TextBox field, string filter)
    {
        using (var dialog = new OpenFileDialog { Filter = filter, FileName = field.Text, RestoreDirectory = true })
            if (dialog.ShowDialog(this) == DialogResult.OK) { field.Text = dialog.FileName; SaveSettings(); }
    }

    private string T(string value) { return language == null ? value : language.Translate(value); }
    private void SetStatus(string message) { status.Text = T(message); }

    private void Translate(Control control, string message)
    {
        labels.Add(control, message);
        control.Text = T(message);
    }

    private void ApplyLanguage()
    {
        Text = T("Project Helghast setup");
        foreach (var label in labels) label.Key.Text = T(label.Value);
        languagePicker.Text = language + "  ▾";
        languagePicker.AccessibleName = T("Language");
        logScroll.AccessibleName = T("Scroll build output");
        string version = InstalledVersion();
        setupCaption.Text = version == "" ? T("Portable setup") : T("Current version") + " " + version;
        RefreshBuildButton();
        OnLanguageChanged();
    }

    private string InstalledVersion()
    {
        try
        {
            using (var file = File.OpenText(Path.Combine(root, "VERSION.txt")))
            {
                string version = (file.ReadLine() ?? "").Trim();
                return Regex.IsMatch(version, @"^v?\d+(?:\.\d+){1,3}(?:[-+][A-Za-z0-9.-]{1,36})?$") ? version : "";
            }
        }
        catch (IOException) { return ""; }
        catch (UnauthorizedAccessException) { return ""; }
    }

    partial void AddBuildOptions(List<string> args);
    partial void OnBuildStateChanged();
    partial void OnLanguageChanged();

    private void TryAction(Action action)
    {
        try { action(); }
        catch (Exception ex) { status.Text = ex.Message; }
    }

    private string Absolute(string path)
    {
        path = path.Trim().Trim('"');
        return path == "" ? "" : Path.GetFullPath(Path.Combine(root, path));
    }

    private string RelativeSelection(string path)
    {
        string full = Absolute(path);
        if (string.Equals(full, root, StringComparison.OrdinalIgnoreCase)) return ".";
        return full.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? full.Substring(prefix.Length) : "";
    }

    private string RestoreSelection(string path)
    {
        return path != "" && !Path.IsPathRooted(path) && RelativeSelection(path) != "" ? Absolute(path) : "";
    }

    private void CheckOutputPath(string path)
    {
        if ((File.Exists(path) || Directory.Exists(path)) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new IOException(T("Setup cannot write through a link:") + " " + path);
    }

    private void LoadSettings()
    {
        string code = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName;
        string path = Path.Combine(dataDir, "settings.json");
        TryAction(() =>
        {
            CheckOutputPath(dataDir);
            CheckOutputPath(path);
            if (!File.Exists(path)) return;
            var saved = json.Deserialize<Dictionary<string, string>>(File.ReadAllText(path));
            dump.Text = RestoreSelection(ReadSetting(saved, "dump"));
            update.Text = RestoreSelection(ReadSetting(saved, "update"));
            eboot.Text = RestoreSelection(ReadSetting(saved, "eboot"));
            code = ReadSetting(saved, "language");
        });
        language = Array.Find(languages, item => string.Equals(item.Code, code, StringComparison.OrdinalIgnoreCase)) ?? languages[0];
    }

    private static string ReadSetting(Dictionary<string, string> saved, string key)
    {
        string value;
        return saved != null && saved.TryGetValue(key, out value) ? value ?? "" : "";
    }

    private void SaveSettings()
    {
        CheckOutputPath(dataDir);
        Directory.CreateDirectory(dataDir);
        string path = Path.Combine(dataDir, "settings.json");
        CheckOutputPath(path);
        var settings = new Dictionary<string, string>
        {
            { "dump", RelativeSelection(dump.Text) }, { "update", RelativeSelection(update.Text) },
            { "eboot", RelativeSelection(eboot.Text) }, { "language", language.Code }
        };
        string pending = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllText(pending, json.Serialize(settings), new UTF8Encoding(false));
            if (File.Exists(path)) File.Replace(pending, path, null);
            else File.Move(pending, path);
        }
        finally { if (File.Exists(pending)) File.Delete(pending); }
    }

    private void OpenLog()
    {
        CheckOutputPath(dataDir);
        CheckOutputPath(logFile);
        if (File.Exists(logFile)) Process.Start(new ProcessStartInfo(logFile) { UseShellExecute = true });
        else SetStatus("The build log is not available yet.");
    }

    private ProcessStartInfo BuildCommand(string disc, string updateFolder, string elf)
    {
        var args = new List<string>
        {
            "--root", root, "--portable", "--dump", disc, "--update", updateFolder,
            "--log-dir", dataDir, "--log-name", Path.GetFileName(logFile), "--strict-log-dir", "--stop-file", stopFile
        };
        if (elf != "") args.AddRange(new[] { "--eboot", elf });
        args.AddRange(new[] { "--shaders", shaderWarmup.Checked ? "on" : "off",
            "--cleanup", cleanIntermediates.Checked ? "yes" : "no" });
        AddBuildOptions(args);
        return PythonCommand("firstrun.py", args);
    }

    private ProcessStartInfo PythonCommand(string script, IEnumerable<string> arguments)
    {
        var args = new List<string> { "-B", "-u", "-X", "utf8", Path.Combine(root, "kz3-setup", "release", script) };
        args.AddRange(arguments);
        var command = new ProcessStartInfo(Path.Combine(root, "toolchain", "python", "python.exe"),
            string.Join(" ", args.ConvertAll(Quote)))
        {
            WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        command.EnvironmentVariables["TEMP"] = dataDir;
        command.EnvironmentVariables["TMP"] = dataDir;
        command.EnvironmentVariables["TMPDIR"] = dataDir;
        return command;
    }

    private async Task StartBuild()
    {
        if (running || !inputsReady) return;
        compilationToggle.Checked = true;
        await CheckInputs(true);
        if (running || !build.Enabled || IsDisposed) return;
        try
        {
            string disc = Absolute(dump.Text), patch = Absolute(update.Text), elf = Absolute(eboot.Text);
            SaveSettings();
            foreach (string name in new[] { "build", "game", "logs", "kz3-install.ini" })
                CheckOutputPath(Path.Combine(root, name));
            CheckOutputPath(logFile);
            stopFile = Path.Combine(dataDir, "stop-" + Guid.NewGuid().ToString("N"));
            var command = BuildCommand(disc, patch, elf);
            AppendOutput("");
            phase = null;
            progress.Value = 0;
            SetRunning(true);
            SetStatus("Starting the build…");
            int code = await Task.Run(() => RunBuild(command, line => Invoke((Action)(() => ShowLine(line)))));
            if (code == 0)
            {
                buildAction = "run";
                progress.Value = 100;
                SetStatus("Build completed. Open Project Helghast.exe to play.");
            }
            else if (code == 130)
            {
                var state = await Task.Run(() => ReadBuildState(disc, patch, elf));
                buildAction = RecordedPath(state, "action");
                SetStatus(buildAction == "resume" ? "Build stopped. Select Resume to continue." : "Build stopped.");
            }
            else status.Text = T("Build failed. Exit code") + " " + code.ToString(CultureInfo.InvariantCulture);
            RefreshBuildButton();
        }
        catch (Exception ex) { status.Text = ex.Message; }
        finally
        {
            if (stopFile != null) TryAction(() => File.Delete(stopFile));
            stopFile = null;
            stopping = false;
            SetRunning(false);
        }
    }

    private void SetRunning(bool value)
    {
        running = value;
        inputs.Enabled = languagePicker.Enabled = save.Enabled = !value;
        RefreshBuildButton();
        cancel.Enabled = value;
        if (!value) ScheduleInputCheck();
        shaderWarmup.Enabled = cleanIntermediates.Enabled = !running;
        OnBuildStateChanged();
    }

    private void RequestStop()
    {
        if (stopFile == null || stopping) return;
        CheckOutputPath(dataDir);
        using (new FileStream(stopFile, FileMode.CreateNew, FileAccess.Write)) { }
        stopping = true;
        cancel.Enabled = false;
        SetStatus("Stopping the build…");
    }

    private void ShowLine(string line)
    {
        var match = ProgressLine.Match(line);
        double percent;
        if (!match.Success || !double.TryParse(match.Groups[3].Value, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out percent))
        {
            AppendOutput(line);
            return;
        }
        progress.Value = Math.Max(0, Math.Min(100, (int)percent));
        string step = match.Groups[2].Value, label;
        string current = "[" + match.Groups[1].Value + "] " + (Phases.TryGetValue(step, out label) ? T(label) : step);
        if (phase != current) AppendOutput(current);
        phase = current;
        if (!stopping) status.Text = current + "  ·  " + progress.Value + " %";
    }

    private void AppendOutput(string line)
    {
        if (output.TextLength > 50000) output.Text = output.Text.Substring(20000);
        output.AppendText(line + Environment.NewLine);
        logScroll.Invalidate();
    }

    internal static int RunBuild(ProcessStartInfo command, Action<string> output)
    {
        using (var process = new Process { StartInfo = command })
        {
            process.OutputDataReceived += delegate(object s, DataReceivedEventArgs e) { if (e.Data != null) output(e.Data); };
            process.ErrorDataReceived += delegate(object s, DataReceivedEventArgs e) { if (e.Data != null) output(e.Data); };
            process.Start();
            process.StandardInput.Close();
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            process.WaitForExit();
            return process.ExitCode;
        }
    }

    private static string Quote(string argument)
    {
        return "\"" + Regex.Replace(argument, @"(\\*)""|(\\+)$", m =>
            m.Groups[1].Success ? m.Groups[1].Value + m.Groups[1].Value + "\\\"" : m.Value + m.Value) + "\"";
    }
}
