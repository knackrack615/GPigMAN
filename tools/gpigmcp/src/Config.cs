// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: gpigmcp.ini reader (tiny parser: [Bridge] section, key=value, ';' or '#' comments,
// inline " ;" comments stripped). Every key has a default; Bind has none on purpose (it must be an IPv4 address
// of this PC: 127.0.0.1 for a client on the same PC, or the LAN address).
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;

namespace GpigMcp
{
    public sealed class Config
    {
        public string FilePath = "";
        public string Bind = "";
        public IPAddress BindAddr;
        public int Port = 8765;
        public List<IPAddress> AllowRemote = new List<IPAddress>();
        public string Pipe = "gpigman";
        public string TokenFile = "%LOCALAPPDATA%\\GPigMAN\\mcp.token";
        public string ImageFormat = "jpeg";
        public int ImageQuality = 80;
        public int MaxImageWidth = 960;
        public int ImageWidthCap = 1920;
        public bool PromptOnActions = false;
        public bool LogEnabled = true;
        public List<string> Warnings = new List<string>();

        public const string DefaultAllowRemote = "127.0.0.1";

        public static Config Load(string path, out string error)
        {
            error = null;
            Config c = new Config();
            c.FilePath = path;
            c.AllowRemote.Add(IPAddress.Parse(DefaultAllowRemote));
            if (!File.Exists(path)) { error = "config file not found: " + path; return null; }
            string[] lines;
            try { lines = File.ReadAllLines(path, Encoding.UTF8); }
            catch (Exception e) { error = "cannot read " + path + ": " + e.Message; return null; }

            string section = "";
            HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for (int ln = 0; ln < lines.Length; ln++)
            {
                string line = lines[ln].Trim();
                if (line.Length == 0 || line[0] == ';' || line[0] == '#') continue;
                if (line[0] == '[')
                {
                    int e = line.IndexOf(']');
                    section = e > 1 ? line.Substring(1, e - 1).Trim() : "";
                    continue;
                }
                if (!string.Equals(section, "Bridge", StringComparison.OrdinalIgnoreCase)) continue;
                int eq = line.IndexOf('=');
                if (eq <= 0) { c.Warnings.Add("line " + (ln + 1) + ": ignored (no '=')"); continue; }
                string key = line.Substring(0, eq).Trim();
                string val = StripComment(line.Substring(eq + 1)).Trim();
                if (seen.Contains(key)) c.Warnings.Add("line " + (ln + 1) + ": duplicate key " + key + " (last one wins)");
                seen.Add(key);
                string err = c.Apply(key, val);
                if (err != null) c.Warnings.Add("line " + (ln + 1) + ": " + err);
            }

            c.TokenFile = Environment.ExpandEnvironmentVariables(c.TokenFile);
            if (c.TokenFile.IndexOf('%') >= 0) { error = "TokenFile has an unexpanded variable: " + c.TokenFile; return null; }
            if (c.ImageWidthCap < c.MaxImageWidth) c.ImageWidthCap = c.MaxImageWidth;
            return c;
        }

        static string StripComment(string v)
        {
            for (int i = 1; i < v.Length; i++)
                if ((v[i] == ';' || v[i] == '#') && (v[i - 1] == ' ' || v[i - 1] == '\t')) return v.Substring(0, i);
            return v;
        }

        string Apply(string key, string val)
        {
            switch (key.ToLowerInvariant())
            {
                case "bind": Bind = val; return null;
                case "port":
                    {
                        int p;
                        if (!int.TryParse(val, NumberStyles.None, CultureInfo.InvariantCulture, out p) || p < 1 || p > 65535)
                            return "Port must be 1..65535 (kept " + Port + ")";
                        Port = p; return null;
                    }
                case "allowremote":
                    {
                        List<IPAddress> l = new List<IPAddress>();
                        foreach (string part in val.Split(','))
                        {
                            string s = part.Trim();
                            if (s.Length == 0) continue;
                            IPAddress a;
                            if (!IPAddress.TryParse(s, out a) || a.AddressFamily != AddressFamily.InterNetwork
                                || a.Equals(IPAddress.Any) || a.Equals(IPAddress.Broadcast))
                                return "AllowRemote: '" + s + "' is not a single IPv4 address (kept " + DefaultAllowRemote + ")";
                            l.Add(a);
                        }
                        if (l.Count == 0) return "AllowRemote is empty (kept " + DefaultAllowRemote + ")";
                        AllowRemote = l; return null;
                    }
                case "pipe":
                    {
                        if (val.Length == 0 || val.Length > 64) return "Pipe name must be 1..64 characters";
                        foreach (char ch in val)
                            if (!(char.IsLetterOrDigit(ch) || ch == '_' || ch == '-' || ch == '.') || ch > 0x7E)
                                return "Pipe name may only contain A-Z a-z 0-9 _ - .";
                        Pipe = val; return null;
                    }
                case "tokenfile": if (val.Length == 0) return "TokenFile is empty"; TokenFile = val; return null;
                case "imageformat":
                    {
                        string f = val.ToLowerInvariant();
                        if (f == "jpg") f = "jpeg";
                        if (f != "jpeg" && f != "png") return "ImageFormat must be jpeg or png";
                        ImageFormat = f; return null;
                    }
                case "imagequality": return IntClamp(val, 40, 95, ref ImageQuality, "ImageQuality");
                case "maximagewidth": return IntClamp(val, 64, 1920, ref MaxImageWidth, "MaxImageWidth");
                case "imagewidthcap": return IntClamp(val, 64, 1920, ref ImageWidthCap, "ImageWidthCap");
                case "promptonactions": return Bool(val, ref PromptOnActions, "PromptOnActions");
                case "log": return Bool(val, ref LogEnabled, "Log");
                default: return "unknown key " + key;
            }
        }

        static string IntClamp(string val, int lo, int hi, ref int field, string name)
        {
            int v;
            if (!int.TryParse(val, NumberStyles.None, CultureInfo.InvariantCulture, out v)) return name + " is not a number";
            if (v < lo) v = lo;
            if (v > hi) v = hi;
            field = v;
            return null;
        }

        static string Bool(string val, ref bool field, string name)
        {
            if (val == "1") { field = true; return null; }
            if (val == "0") { field = false; return null; }
            return name + " must be 0 or 1";
        }

        // Bind must be a concrete IPv4 address owned by this host (never 0.0.0.0 / ::).
        public string ValidateBind()
        {
            if (Bind.Length == 0) return "Bind= is empty: set it to 127.0.0.1 (client on this PC) or this PC's LAN IPv4 address";
            IPAddress a;
            if (!IPAddress.TryParse(Bind, out a) || a.AddressFamily != AddressFamily.InterNetwork)
                return "Bind=" + Bind + " is not an IPv4 address";
            if (a.Equals(IPAddress.Any) || a.Equals(IPAddress.Broadcast))
                return "Bind=" + Bind + " is not allowed (bind one address, never all interfaces)";
            bool owned = false;
            try
            {
                foreach (NetworkInterface ni in NetworkInterface.GetAllNetworkInterfaces())
                {
                    foreach (UnicastIPAddressInformation ua in ni.GetIPProperties().UnicastAddresses)
                        if (ua.Address.AddressFamily == AddressFamily.InterNetwork && ua.Address.Equals(a)) { owned = true; break; }
                    if (owned) break;
                }
            }
            catch (Exception e) { return "cannot list this host's addresses: " + e.Message; }
            if (!owned) return "Bind=" + Bind + " is not an address of this PC (DHCP lease changed?)";
            BindAddr = a;
            return null;
        }

        public string AllowRemoteText()
        {
            List<string> l = new List<string>();
            foreach (IPAddress a in AllowRemote) l.Add(a.ToString());
            return string.Join(",", l.ToArray());
        }
    }
}
