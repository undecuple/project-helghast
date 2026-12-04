// SPDX-License-Identifier: MIT

using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;

internal sealed class LanguageCatalog
{
    private static readonly Regex Field = new Regex("^(msgid|msgstr)\\s+(\".*\")$");
    private readonly Dictionary<string, string> messages;
    private readonly string name;
    internal string Code { get; private set; }

    private LanguageCatalog(string code, string name, Dictionary<string, string> messages)
    {
        Code = code;
        this.name = name;
        this.messages = messages;
    }

    public override string ToString() { return name; }

    internal string Translate(string message)
    {
        string translation;
        return messages.TryGetValue(message, out translation) ? translation : message;
    }

    internal static LanguageCatalog[] LoadAll(string directory)
    {
        var available = new List<LanguageCatalog>
        {
            new LanguageCatalog("en", "English", new Dictionary<string, string>(StringComparer.Ordinal))
        };
        if (!Directory.Exists(directory)) return available.ToArray();

        foreach (string file in Directory.GetFiles(directory, "*.po"))
        {
            if (!string.Equals(Path.GetExtension(file), ".po", StringComparison.OrdinalIgnoreCase)) continue;
            string code = Path.GetFileNameWithoutExtension(file);
            try
            {
                if (string.Equals(code, "en", StringComparison.OrdinalIgnoreCase)) available[0] = Read(file, "en", "English");
                else available.Add(Read(file, code, code));
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            catch (ArgumentException) { }
        }
        available.Sort(1, available.Count - 1, Comparer<LanguageCatalog>.Create(
            (a, b) => StringComparer.CurrentCultureIgnoreCase.Compare(a.name, b.name)));
        return available.ToArray();
    }

    private static LanguageCatalog Read(string file, string code, string defaultName)
    {
        var messages = new Dictionary<string, string>(StringComparer.Ordinal);
        StringBuilder id = null, text = null;
        bool fuzzy = false, unsupported = false;
        Action commit = delegate
        {
            if (id != null && text != null && text.Length != 0 && !fuzzy && !unsupported)
                messages[id.ToString()] = text.ToString();
            id = text = null;
            fuzzy = unsupported = false;
        };
        foreach (string raw in File.ReadLines(file, new UTF8Encoding(false, true)))
        {
            string line = raw.Trim();
            if (line.Length == 0)
            {
                commit();
                continue;
            }
            if (line.StartsWith("#", StringComparison.Ordinal))
            {
                if (text != null) commit();
                if (line.StartsWith("#,", StringComparison.Ordinal))
                    fuzzy |= Regex.IsMatch(line, @"(?:^|[\s,])fuzzy(?:[\s,]|$)");
                continue;
            }
            if (line.StartsWith("msgctxt ", StringComparison.Ordinal) || line.StartsWith("msgid_plural ", StringComparison.Ordinal))
            {
                unsupported = true;
                continue;
            }
            var field = Field.Match(line);
            if (field.Success)
            {
                if (field.Groups[1].Value == "msgid")
                {
                    if (id != null) commit();
                    id = new StringBuilder(Unquote(field.Groups[2].Value));
                }
                else text = new StringBuilder(Unquote(field.Groups[2].Value));
            }
            else if (!unsupported && line.Length >= 2 && line[0] == '"' && line[line.Length - 1] == '"')
            {
                var current = text ?? id;
                if (current != null) current.Append(Unquote(line));
            }
        }
        commit();
        string name = defaultName, header;
        if (messages.TryGetValue("", out header))
        {
            var match = Regex.Match(header, @"(?m)^X-Language-Name:[ \t]*(.+)$");
            if (match.Success && match.Groups[1].Value.Trim().Length > 0) name = match.Groups[1].Value.Trim();
            messages.Remove("");
        }
        return new LanguageCatalog(code, name, messages);
    }

    private static string Unquote(string value) { return Regex.Unescape(value.Substring(1, value.Length - 2)); }
}
