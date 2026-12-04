// SPDX-License-Identifier: MIT

using System;
using System.Collections.Generic;
using System.Text;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;

internal sealed partial class SetupWindow
{
    private readonly Timer inputCheckTimer = new Timer { Interval = 400 };
    private int inputRevision, checkedRevision = -1;
    private bool checkingInputs, inputsReady;
    private string buildAction;

    private void InitializeInputCheck()
    {
        build.Enabled = false;
        foreach (var field in new[] { dump, update, eboot })
            field.TextChanged += delegate { QueueInputCheck(); };
        shaderWarmup.CheckedChanged += delegate { RefreshBuildButton(); };
        cleanIntermediates.CheckedChanged += delegate { RefreshBuildButton(); };
        inputCheckTimer.Tick += async delegate { await CheckInputs(); };
        Shown += delegate { ScheduleInputCheck(); };
    }

    private void QueueInputCheck()
    {
        inputRevision++;
        inputsReady = build.Enabled = false;
        buildAction = null;
        RefreshBuildButton();
        foreach (var field in new[] { dump, update, eboot }) field.BackColor = Surface;
        ScheduleInputCheck();
    }

    private void ScheduleInputCheck()
    {
        inputCheckTimer.Stop();
        if (!running && !checkingInputs && checkedRevision != inputRevision)
            inputCheckTimer.Start();
    }

    private void RefreshBuildButton()
    {
        bool runOptions = shaderWarmup.Checked || cleanIntermediates.Checked;
        build.Enabled = inputsReady && !running && (buildAction != "run" || runOptions);
        string message = "Build";
        if (buildAction == "resume") message = "Resume";
        else if (buildAction == "rebuild") message = "Rebuild";
        else if (buildAction == "run") message = runOptions ? "Run build options" : "Already built";
        build.Text = T(message);
    }

    private string BuildStateMessage()
    {
        switch (buildAction)
        {
            case "run": return "Already built. Open Project Helghast.exe to play.";
            case "rebuild": return "This build needs to be rebuilt.";
            case "resume": return "The build can be resumed.";
            case "missing-inputs": return "Select the game files again to build.";
            default: return null;
        }
    }

    private async Task CheckInputs(bool refresh = false)
    {
        inputCheckTimer.Stop();
        if (running || checkingInputs || (!refresh && checkedRevision == inputRevision)) return;
        int revision = inputRevision;
        checkingInputs = true;
        inputsReady = build.Enabled = false;
        try
        {
            string disc = Absolute(dump.Text), patch = Absolute(update.Text), elf = Absolute(eboot.Text);
            if (disc == "" || patch == "" || elf == "")
            {
                var existing = await Task.Run(() => ReadBuildState());
                if (IsDisposed || revision != inputRevision || running) return;
                buildAction = RecordedPath(existing, "action");
                RefreshBuildButton();
                output.Clear();
                SetStatus(BuildStateMessage() ?? "Select the disc copy, patch folder and EBOOT.elf.");
                return;
            }

            SetStatus("Checking the selected paths…");
            var errors = new StringBuilder();
            var args = new[] { "--root", root, "--dump", disc, "--update", patch, "--eboot", elf, "--skip-archive-hash" };
            var command = PythonCommand("firstrun_check.py", args);
            int code = await Task.Run(() => RunBuild(command, line =>
            {
                lock (errors) errors.AppendLine(line);
            }));
            if (IsDisposed || revision != inputRevision) return;
            if (code == 0)
            {
                var state = await Task.Run(() => ReadBuildState(disc, patch, elf));
                if (IsDisposed || revision != inputRevision || running) return;
                buildAction = RecordedPath(state, "action");
            }

            inputsReady = code == 0;
            RefreshBuildButton();
            if (running) return;
            if (inputsReady)
                SetStatus(BuildStateMessage() ?? (buildAction == "" ?
                    "Game files verified. Previous build status unavailable." : "Game files verified. Ready to build."));
            else SetStatus("Review the selected paths. The log shows the details.");
            var text = errors.ToString();
            output.Text = text;
            if (!inputsReady)
            {
                foreach (var line in text.Split('\n'))
                {
                    if (line.StartsWith("FAIL D", StringComparison.Ordinal)) dump.BackColor = Pressed;
                    if (line.StartsWith("FAIL U", StringComparison.Ordinal)) update.BackColor = Pressed;
                    if (line.StartsWith("FAIL E", StringComparison.Ordinal) || line.StartsWith("FAIL H", StringComparison.Ordinal))
                        eboot.BackColor = Pressed;
                }
            }
        }
        catch (Exception ex)
        {
            if (!IsDisposed && revision == inputRevision && !running)
                status.Text = T("Could not check the selected paths.") + " " + ex.Message;
        }
        finally
        {
            checkingInputs = false;
            if (!IsDisposed)
            {
                if (revision == inputRevision) checkedRevision = revision;
                else ScheduleInputCheck();
            }
        }
    }

    private Dictionary<string, object> ReadBuildState(string disc = "", string patch = "", string elf = "")
    {
        try
        {
            var args = new List<string> { "--root", root, "--build-state" };
            if (disc != "" && patch != "" && elf != "")
                args.AddRange(new[] { "--dump", disc, "--update", patch, "--eboot", elf });
            var result = new StringBuilder();
            var command = PythonCommand("firstrun.py", args);
            int code = RunBuild(command, line => { lock (result) result.AppendLine(line); });
            return code == 0 ? new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(result.ToString()) : null;
        }
        catch (Exception) { return null; } // A build-state read failure does not invalidate the game files.
    }

    private static string RecordedPath(Dictionary<string, object> values, string name)
    {
        object value;
        return values != null && values.TryGetValue(name, out value) ? value as string ?? "" : "";
    }

}
