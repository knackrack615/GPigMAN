// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: gpigmcp.log next to the exe (5 MB x 3 rotation), thread-safe, console echo.
// Callers never pass client text as a format string: every line is built with string concatenation and
// Sanitize() replaces control characters. The bearer token is never logged (only its SHA-256 prefix).
using System;
using System.Globalization;
using System.IO;
using System.Text;

namespace GpigMcp
{
    public static class Log
    {
        static readonly object sync = new object();
        static string path;
        static bool fileOn;
        static bool consoleOn = true;
        const long MaxBytes = 5L * 1024 * 1024;

        public static void Init(string dir, bool file)
        {
            lock (sync)
            {
                fileOn = file;
                path = Path.Combine(dir, "gpigmcp.log");
            }
        }

        public static void SetConsole(bool on) { consoleOn = on; }

        public static string Sanitize(string s, int max)
        {
            if (s == null) return "";
            StringBuilder sb = new StringBuilder(Math.Min(s.Length, max) + 4);
            for (int i = 0; i < s.Length && sb.Length < max; i++)
            {
                char c = s[i];
                sb.Append(Bad(c) ? '?' : c);
            }
            if (s.Length > max) sb.Append("...");
            return sb.ToString();
        }

        // Control characters and every UTF-16 surrogate become '?' (review 2026-11-10: a cut could leave a lone surrogate,
        // which the proxy's strict JSON reader refuses: rpc.client with such a client name dropped the pipe in a loop).
        static bool Bad(char c)
        {
            return c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) || (c >= 0xD800 && c <= 0xDFFF);
        }

        // Like Sanitize, but keeps line breaks and tabs (tool descriptions).
        public static string Sanitize2(string s, int max)
        {
            if (s == null) return "";
            StringBuilder sb = new StringBuilder(Math.Min(s.Length, max) + 4);
            for (int i = 0; i < s.Length && sb.Length < max; i++)
            {
                char c = s[i];
                if (c == '\n' || c == '\t') sb.Append(c);
                else if (c == '\r') continue;
                else sb.Append(Bad(c) ? '?' : c);
            }
            if (s.Length > max) sb.Append("...");
            return sb.ToString();
        }

        public static void Line(string text)
        {
            string line = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture) + " " + Sanitize(text, 4000);
            lock (sync)
            {
                if (consoleOn)
                {
                    try { Console.WriteLine(line); } catch (Exception) { }
                }
                if (!fileOn || path == null) return;
                try
                {
                    FileInfo fi = new FileInfo(path);
                    if (fi.Exists && fi.Length > MaxBytes) Rotate();
                    using (StreamWriter w = new StreamWriter(path, true, new UTF8Encoding(false)))
                        w.WriteLine(line);
                }
                catch (Exception) { }
            }
        }

        static void Rotate()
        {
            string p1 = path + ".1", p2 = path + ".2";
            try { if (File.Exists(p2)) File.Delete(p2); } catch (Exception) { }
            try { if (File.Exists(p1)) File.Move(p1, p2); } catch (Exception) { }
            try { File.Move(path, p1); } catch (Exception) { }
        }

        // One-per-interval limiter for noisy lines (auth failures, rejected remotes).
        static readonly System.Collections.Generic.Dictionary<string, DateTime> lastByKey =
            new System.Collections.Generic.Dictionary<string, DateTime>(StringComparer.Ordinal);

        public static void Limited(string key, int seconds, string text)
        {
            DateTime now = DateTime.UtcNow;
            lock (lastByKey)
            {
                DateTime last;
                if (lastByKey.TryGetValue(key, out last) && (now - last).TotalSeconds < seconds) return;
                if (lastByKey.Count > 1024) lastByKey.Clear();
                lastByKey[key] = now;
            }
            Line(text);
        }
    }
}
