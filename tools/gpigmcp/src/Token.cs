// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: bearer token create / load / compare.
// The token is 32 random bytes (RNGCryptoServiceProvider), base64url, 43 characters. The file gets a protected DACL
// (this user + SYSTEM, FullControl, no inheritance); its folder gets the same only when --new-token creates it.
// The token is printed once by --new-token and never logged; logs and --token-hash show only the first 16 hex digits
// of its SHA-256.
using System;
using System.IO;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;

namespace GpigMcp
{
    public sealed class TokenStore
    {
        byte[] token;          // ASCII bytes of the trimmed token
        public string HashPrefix = "";

        public const int MinLength = 32;

        public static bool IsWindows
        {
            get { return Environment.OSVersion.Platform == PlatformID.Win32NT; }
        }

        public static string HashPrefixOf(string tok)
        {
            using (SHA256 sha = SHA256.Create())
            {
                byte[] h = sha.ComputeHash(Encoding.ASCII.GetBytes(tok));
                StringBuilder sb = new StringBuilder();
                for (int i = 0; i < 8; i++) sb.Append(h[i].ToString("x2"));
                return sb.ToString();
            }
        }

        // Loads and checks the token file. Returns null on success, else the reason.
        public string Load(string file)
        {
            string text;
            try
            {
                if (!File.Exists(file)) return "token file not found: " + file + " (run gpigmcp.exe --new-token as the desktop user)";
                text = File.ReadAllText(file, Encoding.ASCII).Trim();
            }
            catch (Exception e) { return "cannot read token file " + file + ": " + e.Message; }
            if (text.Length < MinLength) return "token in " + file + " is shorter than " + MinLength + " characters";
            if (text.Length > 512) return "token in " + file + " is longer than 512 characters";
            foreach (char c in text)
                if (c <= 0x20 || c > 0x7E) return "token in " + file + " contains spaces or non-ASCII characters";
            token = Encoding.ASCII.GetBytes(text);
            HashPrefix = HashPrefixOf(text);
            string warn = CheckAcl(file);
            if (warn != null) Log.Line("[token] WARNING: " + warn);
            return null;
        }

        // Constant-time compare of the presented token with the stored one.
        public bool Matches(string presented)
        {
            byte[] mine = token;
            if (mine == null || presented == null) return false;
            byte[] p = new byte[presented.Length];
            for (int i = 0; i < presented.Length; i++)
            {
                char c = presented[i];
                p[i] = c > 0x7E ? (byte)0 : (byte)c;
            }
            byte[] other = p.Length == mine.Length ? p : mine;   // dummy compare on length mismatch
            int diff = p.Length ^ mine.Length;
            for (int i = 0; i < mine.Length; i++) diff |= mine[i] ^ other[i];
            return diff == 0;
        }

        static string CheckAcl(string file)
        {
            if (!IsWindows) return null;
            try
            {
                FileSecurity fs = File.GetAccessControl(file);
                AuthorizationRuleCollection rules = fs.GetAccessRules(true, true, typeof(SecurityIdentifier));
                SecurityIdentifier me = WindowsIdentity.GetCurrent().User;
                SecurityIdentifier sys = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);
                SecurityIdentifier admins = new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null);
                foreach (FileSystemAccessRule r in rules)
                {
                    if (r.AccessControlType != AccessControlType.Allow) continue;
                    SecurityIdentifier sid = r.IdentityReference as SecurityIdentifier;
                    if (sid == null || sid.Equals(me) || sid.Equals(sys) || sid.Equals(admins)) continue;
                    if ((r.FileSystemRights & (FileSystemRights.ReadData | FileSystemRights.FullControl)) != 0)
                        return "token file " + file + " is readable by " + sid.Value + " (re-run --new-token to reset its ACL)";
                }
            }
            catch (Exception e) { return "cannot check the token file ACL: " + e.Message; }
            return null;
        }

        // --new-token: generate, write with a user+SYSTEM DACL, print once. Returns a process exit code.
        public static int CreateNew(string file)
        {
            if (IsWindows)
            {
                SecurityIdentifier me = WindowsIdentity.GetCurrent().User;
                if (me != null && me.IsWellKnown(WellKnownSidType.LocalSystemSid))
                {
                    Console.Error.WriteLine("Refusing: running as SYSTEM. Run --new-token as the desktop user (the bridge runs as that user).");
                    return 2;
                }
            }
            byte[] raw = new byte[32];
            using (RNGCryptoServiceProvider rng = new RNGCryptoServiceProvider()) rng.GetBytes(raw);
            string tok = Convert.ToBase64String(raw).TrimEnd('=').Replace('+', '-').Replace('/', '_');
            Array.Clear(raw, 0, raw.Length);
            try
            {
                string dir = Path.GetDirectoryName(Path.GetFullPath(file));
                if (IsWindows) WriteProtected(dir, file, tok);
                else
                {
                    Directory.CreateDirectory(dir);
                    File.WriteAllText(file, tok + "\n", Encoding.ASCII);
                    Console.Error.WriteLine("Note: not Windows, no ACL applied; restrict the file yourself (chmod 600).");
                }
            }
            catch (Exception e)
            {
                Console.Error.WriteLine("Cannot write " + file + ": " + e.Message);
                return 2;
            }
            Console.WriteLine("New GPigMAN MCP token written to " + file);
            Console.WriteLine("Give it to your MCP client as the header \"Authorization: Bearer <token>\". It is shown only once:");
            Console.WriteLine();
            Console.WriteLine(tok);
            Console.WriteLine();
            Console.WriteLine("SHA-256 prefix (to compare copies of the token): " + HashPrefixOf(tok));
            Console.WriteLine("A running bridge keeps the old token until it is restarted.");
            Log.Line("[token] new token written to " + file + ", sha256 prefix " + HashPrefixOf(tok));
            return 0;
        }

        static void WriteProtected(string dir, string file, string tok)
        {
            SecurityIdentifier me = WindowsIdentity.GetCurrent().User;
            SecurityIdentifier sys = new SecurityIdentifier(WellKnownSidType.LocalSystemSid, null);

            DirectorySecurity ds = new DirectorySecurity();
            ds.SetAccessRuleProtection(true, false);
            InheritanceFlags inh = InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit;
            ds.AddAccessRule(new FileSystemAccessRule(me, FileSystemRights.FullControl, inh, PropagationFlags.None, AccessControlType.Allow));
            ds.AddAccessRule(new FileSystemAccessRule(sys, FileSystemRights.FullControl, inh, PropagationFlags.None, AccessControlType.Allow));
            // review 2026-11-10: only a folder created here gets the protected DACL. An existing folder (TokenFile may point
            // anywhere: Documents, the game folder ...) keeps its permissions; the token file itself is always protected.
            if (!Directory.Exists(dir)) Directory.CreateDirectory(dir, ds);
            else Console.Error.WriteLine("Note: " + dir + " already exists; its permissions were left as they are (the token file "
                                         + "itself gets this user + SYSTEM only).");

            FileSecurity fs = new FileSecurity();
            fs.SetAccessRuleProtection(true, false);
            fs.AddAccessRule(new FileSystemAccessRule(me, FileSystemRights.FullControl, AccessControlType.Allow));
            fs.AddAccessRule(new FileSystemAccessRule(sys, FileSystemRights.FullControl, AccessControlType.Allow));
            if (File.Exists(file)) File.SetAccessControl(file, fs);
            byte[] data = Encoding.ASCII.GetBytes(tok + "\r\n");
            using (FileStream f = new FileStream(file, FileMode.Create, FileSystemRights.Write | FileSystemRights.ReadPermissions,
                                                 FileShare.None, 4096, FileOptions.WriteThrough, fs))
                f.Write(data, 0, data.Length);
        }
    }
}
