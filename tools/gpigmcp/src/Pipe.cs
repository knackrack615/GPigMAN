// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: named-pipe client for \\.\pipe\gpigman (Layer 1, served by the d3d9 proxy).
//
// Frame: [u32 magic 0x314D5047 "GPM1"][u32 jsonLen][u32 binLen][json UTF-8][bin], little-endian.
//   bridge -> proxy: json <= 1 MiB, bin must be 0.  proxy -> bridge: json <= 4 MiB, bin <= 16 MiB.
// JSON-RPC 2.0, multiplexed by integer id (1..2^31-1), answers may arrive out of order.
// Handshake: rpc.hello (proto 1) then rpc.describe. Notifications: bridge -> proxy rpc.client, rpc.cancel;
// proxy -> bridge rpc.bye.
//
// The pipe is opened OVERLAPPED (PipeOptions.Asynchronous): with a synchronous handle Windows serialises
// all I/O on the file object, so the reader thread's pending ReadFile would block every request write.
// Before connecting, the server process is checked: image must end in \GForce.exe (and equal --game-pid).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
using System.Threading;

namespace GpigMcp
{
    public sealed class PipeResult
    {
        public bool Ok;                 // JSON-RPC result present
        public JValue Result;
        public int Code;                // JSON-RPC error code (when !Ok and TransportError == null)
        public string Message = "";
        public JValue Data;
        public byte[] Bin;
        public string TransportError;   // GAME_NOT_CONNECTED / TIMEOUT / REQUEST_TOO_LARGE (bridge side)
        public bool BridgeTimeout;
        public int ElapsedMs;
        public int PipeId;

        public static PipeResult Transport(string why)
        {
            PipeResult r = new PipeResult();
            r.TransportError = why;
            return r;
        }
    }

    public sealed class PendingCall
    {
        public int Id;
        public string Method = "";
        public readonly ManualResetEvent Done = new ManualResetEvent(false);
        public PipeResult Res;
        public int TimeoutMs;
        public long StartTicks;
        internal PipeClient Owner;

        public PipeResult Wait()
        {
            bool got = Done.WaitOne(TimeoutMs);
            if (!got && Owner != null) Owner.Abandon(this);
            PipeResult r = Res;
            if (r == null)
            {
                r = PipeResult.Transport("TIMEOUT");
                r.BridgeTimeout = true;
                r.PipeId = Id;
            }
            r.ElapsedMs = (int)((Stopwatch.GetTimestamp() - StartTicks) * 1000 / Stopwatch.Frequency);
            return r;
        }
    }

    public sealed class PipeClient
    {
        public const uint Magic = 0x314D5047;   // "GPM1"
        public const int Proto = 1;

        readonly string pipeName;
        readonly int expectPid;
        public Func<Stream> TestConnector;      // selftest (non-Windows): in-memory duplex to the fake game
        public bool SelfTestPipe;                // selftest (Windows): real pipe served by this process

        Stream stream;
        int generation;
        readonly object stateLock = new object();
        readonly object writeLock = new object();
        readonly Dictionary<int, PendingCall> pending = new Dictionary<int, PendingCall>();
        readonly Dictionary<int, string> abandoned = new Dictionary<int, string>();
        int nextId;
        volatile bool ready;
        volatile bool connected;
        volatile bool stopping;
        readonly AutoResetEvent wake = new AutoResetEvent(false);
        Thread loopThread;

        int maxJsonOut = 1024 * 1024;
        int maxJsonIn = 4 * 1024 * 1024;
        int maxBinIn = 16 * 1024 * 1024;

        // State for gpig_status (read without locks; informational).
        public volatile string LastError = "not connected yet";
        public JValue Hello;
        public uint GamePid;
        public string GameImage = "";
        public DateTime ConnectedAtUtc;
        public volatile string ServerNonce = "";
        public int Connects;

        public Action<JValue> OnDescribe;        // ToolCatalog.Update
        public Action OnReady;                   // McpServer: push the current rpc.client state

        public PipeClient(Config c, int gamePid)
        {
            pipeName = c.Pipe;
            expectPid = gamePid;
        }

        public bool Ready { get { return ready; } }
        public string PipeName { get { return pipeName; } }

        public void Start()
        {
            loopThread = new Thread(Loop);
            loopThread.IsBackground = true;
            loopThread.Name = "pipe-connect";
            loopThread.Start();
        }

        public void Stop(string reason)
        {
            stopping = true;
            wake.Set();
            Disconnect(-1, reason, false);
        }

        void Loop()
        {
            string lastLogged = null;
            while (!stopping)
            {
                if (!connected)
                {
                    string why = TryConnectOnce();
                    if (why != null)
                    {
                        LastError = why;
                        if (why != lastLogged) { Log.Line("[pipe] " + why); lastLogged = why; }
                    }
                    else lastLogged = null;
                }
                wake.WaitOne(2000);
            }
        }

        // ---- connect / verify / handshake ----

        string TryConnectOnce()
        {
            string why;
            Stream s = OpenStream(out why);
            if (s == null) return why;
            int gen;
            lock (stateLock)
            {
                stream = s;
                gen = ++generation;
                connected = true;
                maxJsonOut = 1024 * 1024; maxJsonIn = 4 * 1024 * 1024; maxBinIn = 16 * 1024 * 1024;
            }
            Thread rt = new Thread(ReaderMain);
            rt.IsBackground = true;
            rt.Name = "pipe-reader";
            rt.Start(new object[] { s, gen });

            JValue hp = JValue.NewObject()
                .Set("proto", Proto)
                .Set("client", "gpigmcp")
                .Set("version", Program.Version)
                .Set("pid", Process.GetCurrentProcess().Id);
            PipeResult h = BeginCall("rpc.hello", hp, 3000, true).Wait();
            if (!h.Ok)
            {
                string w = "rpc.hello failed: " + Describe(h);
                Disconnect(gen, w, false);
                return w;
            }
            long proto = h.Result.Get("proto") != null ? h.Result.Get("proto").AsLong(-1) : -1;
            if (proto != Proto)
            {
                string w = "proxy speaks pipe proto " + proto + ", bridge needs " + Proto + ": update the bridge or the proxy";
                Disconnect(gen, w, false);
                return w;
            }
            ApplyLimits(h.Result.Get("limits"));
            PipeResult d = BeginCall("rpc.describe", JValue.NewObject(), 5000, true).Wait();
            if (!d.Ok || d.Result == null || !d.Result.IsObject)
            {
                string w = "rpc.describe failed: " + Describe(d);
                Disconnect(gen, w, false);
                return w;
            }
            lock (stateLock)
            {
                if (gen != generation) return "pipe dropped during the handshake";
                Hello = h.Result;
                JValue nonce = h.Result.Get("serverNonce");
                ServerNonce = (nonce != null ? nonce.ToJson() : "") + "#" + gen.ToString(CultureInfo.InvariantCulture);
                ConnectedAtUtc = DateTime.UtcNow;
                Connects++;
                ready = true;
            }
            JValue gv = h.Result.Get("gpigVersion");
            Log.Line("[pipe] connected to " + GameImage + " pid " + GamePid + ", GPigMAN " + (gv != null ? gv.AsString("?") : "?")
                     + ", methods " + (d.Result.Get("methods") != null ? d.Result.Get("methods").Count : 0)
                     + ", methodsHash " + (h.Result.Get("methodsHash") != null ? h.Result.Get("methodsHash").ToJson() : "?"));
            LastError = "";
            try { if (OnDescribe != null) OnDescribe(d.Result); }
            catch (Exception e) { Log.Line("[pipe] describe update failed: " + e.Message); }
            try { if (OnReady != null) OnReady(); }
            catch (Exception e) { Log.Line("[pipe] ready hook failed: " + e.Message); }
            return null;
        }

        void ApplyLimits(JValue lim)
        {
            if (lim == null || !lim.IsObject) return;
            long v;
            JValue j = lim.Get("maxJson");
            if (j != null && j.TryGetLong(out v) && v >= 4096) maxJsonOut = (int)Math.Min(v, 1024L * 1024);
            j = lim.Get("maxRespJson");
            if (j != null && j.TryGetLong(out v) && v >= 65536) maxJsonIn = (int)Math.Min(v, 16L * 1024 * 1024);
            j = lim.Get("maxBin");
            if (j != null && j.TryGetLong(out v) && v >= 0) maxBinIn = (int)Math.Min(v, 32L * 1024 * 1024);
        }

        Stream OpenStream(out string why)
        {
            why = null;
            if (TestConnector != null)
            {
                try { GamePid = (uint)Process.GetCurrentProcess().Id; GameImage = "(selftest fake game)"; return TestConnector(); }
                catch (Exception e) { why = "selftest connector failed: " + e.Message; return null; }
            }
            if (!TokenStore.IsWindows) { why = "named pipes need Windows (use --selftest elsewhere)"; return null; }
            string full = "\\\\.\\pipe\\" + pipeName;
            if (!Native.WaitNamedPipe(full, 1))
            {
                int err = Marshal.GetLastWin32Error();
                if (err == Native.ERROR_FILE_NOT_FOUND)
                {
                    why = "no pipe " + full + " (game not running, or [MCP] Server=0 in the overlay Settings)";
                    return null;
                }
                // ERROR_SEM_TIMEOUT: the single instance is busy (another client); Connect below reports it.
            }
            NamedPipeClientStream c = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut,
                                                                PipeOptions.Asynchronous, TokenImpersonationLevel.Identification);
            try { c.Connect(1000); }
            catch (TimeoutException) { c.Dispose(); why = "pipe " + full + " busy (another client is connected?)"; return null; }
            catch (Exception e) { c.Dispose(); why = "pipe connect failed: " + e.Message; return null; }

            uint pid;
            if (!Native.GetNamedPipeServerProcessId(c.SafePipeHandle, out pid))
            {
                int err = Marshal.GetLastWin32Error();
                c.Dispose();
                why = "GetNamedPipeServerProcessId failed (error " + err + ")";
                return null;
            }
            string img = Native.ImageOf(pid) ?? "";
            // review 2026-11-10: the pipe namespace is global, so the image name alone is spoofable by another local account
            // (an exe named GForce.exe serving \\.\pipe\gpigman while the game is closed). The pipe object must be owned by
            // this user (the proxy sets O:<user SID>) and the serving process must run as this user.
            string idWhy = CheckServerIdentity(c, pid);
            if (idWhy != null)
            {
                c.Dispose();
                why = idWhy;
                return null;
            }
            if (SelfTestPipe)
            {
                if (pid != (uint)Process.GetCurrentProcess().Id)
                {
                    c.Dispose();
                    why = "selftest pipe served by an unexpected process: pid " + pid + " " + img;
                    return null;
                }
            }
            else
            {
                if (!img.EndsWith("\\GForce.exe", StringComparison.OrdinalIgnoreCase))
                {
                    c.Dispose();
                    why = "pipe served by an unexpected process: pid " + pid + " '" + img + "' (expected ...\\GForce.exe); not used";
                    return null;
                }
                if (expectPid > 0 && pid != (uint)expectPid)
                {
                    c.Dispose();
                    why = "pipe served by GForce.exe pid " + pid + ", but --game-pid is " + expectPid + "; not used";
                    return null;
                }
            }
            GamePid = pid;
            GameImage = img;
            return c;
        }

        static string CheckServerIdentity(NamedPipeClientStream c, uint pid)
        {
            SecurityIdentifier me = WindowsIdentity.GetCurrent().User;
            if (me == null) return "cannot read this process's user SID: pipe not used";
            try
            {
                PipeSecurity ps = c.GetAccessControl();
                IdentityReference owner = ps.GetOwner(typeof(SecurityIdentifier));
                if (owner == null || !owner.Equals(me))
                    return "pipe owned by " + (owner != null ? owner.Value : "?") + ", not by this user (" + me.Value + "): not used";
            }
            catch (Exception e) { return "cannot read the pipe owner (" + e.GetType().Name + "): not used"; }
            SecurityIdentifier su = Native.TokenUserOf(pid);
            if (su == null) return "cannot read the user of pipe server pid " + pid + " (error " + Marshal.GetLastWin32Error() + "): not used";
            if (!su.Equals(me)) return "pipe server pid " + pid + " runs as " + su.Value + ", not as this user (" + me.Value + "): not used";
            return null;
        }

        // ---- disconnect ----

        void Disconnect(int gen, string reason, bool fromReader)
        {
            Stream s;
            List<PendingCall> fail;
            lock (stateLock)
            {
                if (gen >= 0 && gen != generation) return;
                if (!connected && stream == null) return;
                s = stream;
                stream = null;
                bool wasReady = ready;
                ready = false;
                connected = false;
                generation++;
                fail = new List<PendingCall>();
                lock (pending)
                {
                    fail.AddRange(pending.Values);
                    pending.Clear();
                }
                if (wasReady) Log.Line("[pipe] disconnected: " + reason);
                LastError = reason;
            }
            try { if (s != null) s.Dispose(); } catch (Exception) { }
            foreach (PendingCall pc in fail)
            {
                pc.Res = PipeResult.Transport("GAME_NOT_CONNECTED: link to the game dropped (" + reason + ")");
                pc.Res.PipeId = pc.Id;
                pc.Done.Set();
            }
        }

        // ---- calls ----

        public PendingCall Begin(string method, JValue prms, int timeoutMs)
        {
            return BeginCall(method, prms, timeoutMs, false);
        }

        public PipeResult Call(string method, JValue prms, int timeoutMs)
        {
            return BeginCall(method, prms, timeoutMs, false).Wait();
        }

        PendingCall BeginCall(string method, JValue prms, int timeoutMs, bool handshake)
        {
            PendingCall pc = new PendingCall();
            pc.Method = method;
            pc.TimeoutMs = Math.Max(100, timeoutMs);
            pc.StartTicks = Stopwatch.GetTimestamp();
            pc.Owner = this;
            Stream s;
            int gen;
            lock (stateLock)
            {
                s = stream;
                gen = generation;
                if (s == null || (!ready && !handshake))
                {
                    pc.Res = PipeResult.Transport("GAME_NOT_CONNECTED");
                    pc.Done.Set();
                    return pc;
                }
            }
            int id;
            lock (pending)
            {
                do
                {
                    nextId = nextId >= int.MaxValue - 1 ? 1 : nextId + 1;
                }
                while (pending.ContainsKey(nextId));
                id = nextId;
                pc.Id = id;
                pending[id] = pc;
            }
            JValue req = JValue.NewObject()
                .Set("jsonrpc", "2.0")
                .Set("id", id)
                .Set("method", method)
                .Set("params", prms ?? JValue.NewObject());
            string json = req.ToJson();
            if (json.Length > maxJsonOut)
            {
                lock (pending) pending.Remove(id);
                pc.Res = PipeResult.Transport("REQUEST_TOO_LARGE: " + json.Length + " bytes (pipe limit " + maxJsonOut + ")");
                pc.Done.Set();
                return pc;
            }
            string werr = WriteFrame(s, json);
            if (werr != null)
            {
                Disconnect(gen, "write failed: " + werr, false);
                lock (pending) pending.Remove(id);
                if (pc.Res == null)
                {
                    pc.Res = PipeResult.Transport("GAME_NOT_CONNECTED: write failed (" + werr + ")");
                    pc.Done.Set();
                }
            }
            return pc;
        }

        internal void Abandon(PendingCall pc)
        {
            bool removed;
            lock (pending)
            {
                removed = pending.Remove(pc.Id);
                if (removed)
                {
                    if (abandoned.Count > 256) abandoned.Clear();
                    abandoned[pc.Id] = pc.Method;
                }
            }
            if (removed)
            {
                Log.Line("[pipe] #" + pc.Id + " " + pc.Method + ": no answer within " + pc.TimeoutMs + " ms; sent rpc.cancel");
                Notify("rpc.cancel", JValue.NewObject().Set("id", pc.Id));
            }
        }

        // Fire-and-forget notification (dropped when the link is down).
        public void Notify(string method, JValue prms)
        {
            Stream s;
            int gen;
            lock (stateLock)
            {
                if (!ready || stream == null) return;
                s = stream;
                gen = generation;
            }
            JValue n = JValue.NewObject().Set("jsonrpc", "2.0").Set("method", method).Set("params", prms ?? JValue.NewObject());
            string json = n.ToJson();
            if (json.Length > maxJsonOut) return;
            string werr = WriteFrame(s, json);
            if (werr != null) Disconnect(gen, "write failed: " + werr, false);
        }

        string WriteFrame(Stream s, string json)
        {
            byte[] jb = Encoding.UTF8.GetBytes(json);
            byte[] frame = new byte[12 + jb.Length];
            PutU32(frame, 0, Magic);
            PutU32(frame, 4, (uint)jb.Length);
            PutU32(frame, 8, 0);
            Buffer.BlockCopy(jb, 0, frame, 12, jb.Length);
            try
            {
                lock (writeLock)
                {
                    s.Write(frame, 0, frame.Length);
                    s.Flush();
                }
                return null;
            }
            catch (Exception e) { return e.GetType().Name + ": " + e.Message; }
        }

        public static void PutU32(byte[] b, int off, uint v)
        {
            b[off] = (byte)v; b[off + 1] = (byte)(v >> 8); b[off + 2] = (byte)(v >> 16); b[off + 3] = (byte)(v >> 24);
        }

        public static uint GetU32(byte[] b, int off)
        {
            return (uint)(b[off] | (b[off + 1] << 8) | (b[off + 2] << 16) | (b[off + 3] << 24));
        }

        public static bool ReadExact(Stream s, byte[] b, int off, int n)
        {
            while (n > 0)
            {
                int r = s.Read(b, off, n);
                if (r <= 0) return false;
                off += r; n -= r;
            }
            return true;
        }

        // ---- reader ----

        void ReaderMain(object o)
        {
            object[] a = (object[])o;
            Stream s = (Stream)a[0];
            int gen = (int)a[1];
            string reason = "end of pipe";
            byte[] hdr = new byte[12];
            try
            {
                while (true)
                {
                    if (!ReadExact(s, hdr, 0, 12)) { reason = "the game closed the pipe"; break; }
                    uint magic = GetU32(hdr, 0);
                    uint jl = GetU32(hdr, 4);
                    uint bl = GetU32(hdr, 8);
                    if (magic != Magic) { reason = "protocol violation: bad frame magic 0x" + magic.ToString("X8"); break; }
                    if (jl == 0 || jl > (uint)maxJsonIn) { reason = "protocol violation: json length " + jl; break; }
                    if (bl > (uint)maxBinIn) { reason = "protocol violation: bin length " + bl; break; }
                    byte[] jb = new byte[jl];
                    if (!ReadExact(s, jb, 0, (int)jl)) { reason = "pipe closed inside a frame"; break; }
                    byte[] bin = null;
                    if (bl > 0)
                    {
                        bin = new byte[bl];
                        if (!ReadExact(s, bin, 0, (int)bl)) { reason = "pipe closed inside a frame"; break; }
                    }
                    JValue msg;
                    try { msg = JsonParser.ParseUtf8(jb, 0, jb.Length, JsonParser.DefaultMaxDepth); }
                    catch (JsonException e) { reason = "protocol violation: bad JSON from the proxy (" + e.Message + ")"; break; }
                    if (!msg.IsObject) { reason = "protocol violation: frame JSON is not an object"; break; }
                    string bye = Dispatch(msg, bin);
                    if (bye != null) { reason = bye; break; }
                }
            }
            catch (Exception e)
            {
                reason = "pipe read failed: " + e.GetType().Name + ": " + e.Message;
            }
            Disconnect(gen, reason, true);
        }

        // Returns non-null to end the link (rpc.bye).
        string Dispatch(JValue msg, byte[] bin)
        {
            JValue idv = msg.Get("id");
            JValue mv = msg.Get("method");
            if (idv != null && !idv.IsNull && mv == null)
            {
                long id;
                if (!idv.TryGetLong(out id)) { Log.Line("[pipe] response with a non-integer id ignored"); return null; }
                PendingCall pc;
                string lateMethod = null;
                lock (pending)
                {
                    if (pending.TryGetValue((int)id, out pc)) pending.Remove((int)id);
                    else if (abandoned.TryGetValue((int)id, out lateMethod)) abandoned.Remove((int)id);
                }
                PipeResult r = new PipeResult();
                r.PipeId = (int)id;
                JValue res = msg.Get("result");
                JValue err = msg.Get("error");
                if (res != null) { r.Ok = true; r.Result = res; r.Bin = bin; }
                else if (err != null && err.IsObject)
                {
                    JValue code = err.Get("code");
                    r.Code = code != null ? (int)code.AsLong(-32603) : -32603;
                    JValue m = err.Get("message");
                    r.Message = m != null ? m.AsString("") : "";
                    r.Data = err.Get("data");
                }
                else { r.Code = -32603; r.Message = "malformed response from the proxy"; }
                if (pc != null) { pc.Res = r; pc.Done.Set(); }
                else if (lateMethod != null)
                    Log.Line("[pipe] LATE answer for #" + id + " " + lateMethod + " (after the bridge timeout): "
                             + (r.Ok ? "ok " + Log.Sanitize(r.Result.ToJson(), 300) : "error " + r.Code + " " + Log.Sanitize(r.Message, 200)));
                else Log.Line("[pipe] answer for unknown id #" + id + " ignored");
                return null;
            }
            if (mv != null && mv.IsString && (idv == null || idv.IsNull))
            {
                JValue p = msg.Get("params");
                if (mv.Text == "rpc.bye")
                {
                    JValue rs = p != null ? p.Get("reason") : null;
                    return "the game closed the link (rpc.bye: " + Log.Sanitize(rs != null ? rs.AsString("?") : "?", 120) + ")";
                }
                Log.Limited("pipe-notif:" + mv.Text, 30, "[pipe] notification " + Log.Sanitize(mv.Text, 40) + " ignored");
                return null;
            }
            Log.Limited("pipe-odd", 30, "[pipe] unexpected message ignored");
            return null;
        }

        static string Describe(PipeResult r)
        {
            if (r.TransportError != null) return r.TransportError;
            if (!r.Ok) return "error " + r.Code + " " + r.Message;
            return "ok";
        }

        public JValue StatusJson()
        {
            JValue o = JValue.NewObject();
            o.Set("name", "\\\\.\\pipe\\" + pipeName);
            o.Set("connected", ready);
            o.Set("gamePid", ready ? (long)GamePid : 0);
            o.Set("gameImage", ready ? GameImage : "");
            o.Set("lastError", LastError ?? "");
            o.Set("connects", Connects);
            if (ready)
            {
                o.Set("connectedS", (long)(DateTime.UtcNow - ConnectedAtUtc).TotalSeconds);
                JValue h = Hello;
                if (h != null) o.Set("hello", h.Clone());
            }
            return o;
        }
    }
}
