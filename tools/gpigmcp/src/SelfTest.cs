// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: --selftest fake game. Serves the pipe protocol (GPM1 frames, rpc.hello, rpc.describe, canned
// methods, a binary frame for frame.capture, confirm_required, disabled_by_user, a slow method for the timeout path,
// rpc.bye) so the HTTP/MCP side can be tested end to end without G-Force.
//   Windows: a real named pipe \\.\pipe\gpigman-selftest-<pid> served by this process (the client checks the server
//            PID is our own), so connect/verify/framing run over a real pipe.
//   Elsewhere (local mono check build only): an in-memory duplex stream.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Threading;

namespace GpigMcp
{
    sealed class ByteQueue
    {
        readonly Queue<byte[]> q = new Queue<byte[]>();
        byte[] cur;
        int curPos;
        bool closed;
        readonly object sync = new object();

        public void Write(byte[] b, int off, int n)
        {
            if (n <= 0) return;
            byte[] c = new byte[n];
            Buffer.BlockCopy(b, off, c, 0, n);
            lock (sync)
            {
                if (closed) throw new IOException("pipe closed");
                q.Enqueue(c);
                Monitor.PulseAll(sync);
            }
        }

        public int Read(byte[] b, int off, int n)
        {
            lock (sync)
            {
                while (cur == null && q.Count == 0 && !closed) Monitor.Wait(sync);
                if (cur == null)
                {
                    if (q.Count == 0) return 0;
                    cur = q.Dequeue();
                    curPos = 0;
                }
                int k = Math.Min(n, cur.Length - curPos);
                Buffer.BlockCopy(cur, curPos, b, off, k);
                curPos += k;
                if (curPos >= cur.Length) cur = null;
                return k;
            }
        }

        public void Close()
        {
            lock (sync) { closed = true; Monitor.PulseAll(sync); }
        }
    }

    sealed class DuplexEnd : Stream
    {
        readonly ByteQueue inQ, outQ;

        DuplexEnd(ByteQueue i, ByteQueue o) { inQ = i; outQ = o; }

        public static void Create(out Stream a, out Stream b)
        {
            ByteQueue ab = new ByteQueue(), ba = new ByteQueue();
            a = new DuplexEnd(ba, ab);
            b = new DuplexEnd(ab, ba);
        }

        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return false; } }
        public override bool CanWrite { get { return true; } }
        public override long Length { get { throw new NotSupportedException(); } }
        public override long Position { get { throw new NotSupportedException(); } set { throw new NotSupportedException(); } }
        public override void Flush() { }
        public override long Seek(long offset, SeekOrigin origin) { throw new NotSupportedException(); }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override int Read(byte[] buffer, int offset, int count) { return inQ.Read(buffer, offset, count); }
        public override void Write(byte[] buffer, int offset, int count) { outQ.Write(buffer, offset, count); }

        protected override void Dispose(bool disposing)
        {
            inQ.Close();
            outQ.Close();
            base.Dispose(disposing);
        }
    }

    sealed class FakeGame
    {
        readonly JValue describe;
        readonly Dictionary<string, JValue> schemas = new Dictionary<string, JValue>(StringComparer.Ordinal);
        readonly List<JValue> ring = new List<JValue>();
        readonly object ringLock = new object();
        long seq;
        int frame;
        bool spawnOn;                                              // fake [Spawn] Enabled (test.spawnswitch)
        readonly List<JValue> spawnRecs = new List<JValue>();      // fake spawner records
        int spawnSerial;
        readonly Stopwatch clock = Stopwatch.StartNew();
        readonly string nonce = Guid.NewGuid().ToString("N").Substring(0, 12);
        Timer eventTimer;   // kept referenced so the heartbeat timer is not collected

        public void Stop() { eventTimer.Dispose(); }

        static readonly string[][] Rows = new string[][]
        {
            // name, kind, flags, confirm, timeoutMs, summary, params schema
            new string[] { "rpc.describe", "READ", "[\"BIGRESULT\"]", "never", "1000", "The method registry (this list)",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}" },
            new string[] { "status", "READ", "[]", "never", "1000", "GPigMAN status: version, sigs, features, overlay, [MCP] rows",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}" },
            new string[] { "state.get", "READ", "[]", "never", "1000", "Flow, map, player, focus, jobs, camera",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}" },
            new string[] { "focus.get", "READ", "[]", "never", "1000", "The shared GPigMAN focus",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}" },
            new string[] { "events.poll", "READ", "[\"BIGRESULT\"]", "never", "1000", "Event ring since a seq",
                "{\"type\":\"object\",\"properties\":{\"since\":{\"type\":\"integer\",\"minimum\":0},\"kinds\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":500}},\"additionalProperties\":false}" },
            new string[] { "log.tail", "READ", "[\"BIGRESULT\"]", "never", "1000", "gforce_fix.log lines since a seq",
                "{\"type\":\"object\",\"properties\":{\"since\":{\"type\":\"integer\",\"minimum\":0},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":200},\"grep\":{\"type\":\"string\",\"maxLength\":64}},\"additionalProperties\":false}" },
            new string[] { "frame.capture", "READ", "[]", "never", "2500", "Screenshot of the game (BGRX8 frame, encoded by the bridge)",
                "{\"type\":\"object\",\"properties\":{\"width\":{\"type\":\"integer\",\"minimum\":64,\"maximum\":1920},\"overlay\":{\"type\":\"boolean\"},\"crop\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"w\":{\"type\":\"number\"},\"h\":{\"type\":\"number\"}},\"additionalProperties\":false}},\"additionalProperties\":false}" },
            new string[] { "entity.message", "ACT", "[\"CONFIRM_MAYBE\",\"DRYRUN\",\"FLOW3\"]", "maybe", "3500", "Send a trigger message to an entity",
                "{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"object\",\"properties\":{\"focus\":{\"type\":\"boolean\"},\"idx\":{\"type\":\"integer\"},\"slot\":{\"type\":\"integer\"},\"t\":{\"type\":[\"string\",\"integer\"]},\"aim\":{\"type\":\"boolean\"}},\"additionalProperties\":false},\"msg\":{\"type\":[\"string\",\"integer\"]},\"confirm\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"}},\"required\":[\"target\",\"msg\"],\"additionalProperties\":false}" },
            new string[] { "mem.read", "2", "0", "never", "1000", "Read game memory (SEH-safe)",
                "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":[\"string\",\"integer\"]},\"len\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65536},\"as\":{\"type\":\"string\",\"enum\":[\"hex\",\"u8\",\"u16\",\"u32\",\"i32\",\"f32\",\"ascii\",\"utf16\"]}},\"required\":[\"addr\"],\"additionalProperties\":false}" },
            new string[] { "mem.write", "RAW_WRITE", "[\"CONFIRM_ALWAYS\",\"DESTRUCTIVE\",\"USER_PROMPT\"]", "always", "3500", "Write game memory (logged)",
                "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":[\"string\",\"integer\"]},\"hex\":{\"type\":\"string\",\"maxLength\":767},\"value\":{\"type\":\"number\"},\"as\":{\"type\":\"string\",\"enum\":[\"u8\",\"u16\",\"u32\",\"i32\",\"f32\"]},\"allow_code\":{\"type\":\"boolean\"},\"confirm\":{\"type\":\"boolean\"}},\"required\":[\"addr\",\"confirm\"],\"additionalProperties\":false}" },
            // spawn.* rows: the REAL schemas of gpig_rpc.cpp (spmcp/gen/gen_selftest_rows.py), canned answers in Handle
            new string[] { "spawn.list", "READ", "[\"BIGRESULT\"]", "never", "1000", "Spawner: classes with verdicts, master switch, spawned records",
                "{\"type\":\"object\",\"properties\":{\"class\":{\"type\":[\"string\",\"integer\"],\"description\":\"one class: its name (MO_Mouse or Mouse) or type-table index\"},\"variants\":{\"type\":\"boolean\",\"description\":\"list the variants of each listed class (default: only when class is given; in a level only)\"},\"records\":{\"type\":\"boolean\",\"description\":\"list the spawner records (default true)\"}},\"required\":[],\"additionalProperties\":false}" },
            new string[] { "spawn.create", "ACT", "[\"CONFIRM_MAYBE\",\"DRYRUN\",\"FLOW3\"]", "maybe", "3500", "Spawn an enemy of a class",
                "{\"type\":\"object\",\"properties\":{\"class\":{\"type\":[\"string\",\"integer\"],\"description\":\"class name from spawn.list (MO_Mouse or Mouse) or its type-table index\"},\"variant\":{\"type\":[\"string\",\"integer\"],\"description\":\"variant label or index from spawn.list (default 0 = the class default)\"},\"placement\":{\"type\":\"string\",\"enum\":[\"crosshair\",\"focus\",\"front\"],\"description\":\"crosshair = the game's aim ray, focus = next to the focused target, front = 4 m ahead of the player (default: the user's [Spawn] Placement)\"},\"look\":{\"type\":\"string\",\"enum\":[\"default\",\"dormant\",\"saberlized\"]},\"allied\":{\"type\":\"boolean\",\"description\":\"after the body exists: the Ally operation\"},\"hold\":{\"type\":\"boolean\",\"description\":\"after the body exists: Freeze AI\"},\"keep_zone\":{\"type\":\"boolean\",\"description\":\"the body stays frozen when its area unloads (game flag 0x4000)\"},\"squad\":{\"type\":[\"string\",\"integer\"],\"description\":\"parent squad of a squad-bound class: auto (default), none, or a squad #idx from spawn.list squads[]\"},\"confirm\":{\"type\":\"boolean\",\"description\":\"true = the second click of the overlay's two-click Really?\"},\"dry_run\":{\"type\":\"boolean\",\"description\":\"true = only report the gate verdict, queue nothing\"}},\"required\":[\"class\"],\"additionalProperties\":false}" },
            new string[] { "spawn.despawn", "ACT", "[\"CONFIRM_MAYBE\",\"DRYRUN\",\"DESTRUCTIVE\",\"FLOW3\"]", "maybe", "3500", "Remove an enemy the spawner created",
                "{\"type\":\"object\",\"properties\":{\"record\":{\"type\":\"integer\",\"minimum\":1,\"description\":\"record id from spawn.list / the spawn.create result\"},\"target\":{\"type\":\"object\",\"description\":\"exactly one of {focus:true} (the shared focus = the glowing target; actions act on the focus only) | {idx:N, slot?:S} (placed trigger index on this map) | {t:\\\"0x...\\\", fp:{vt,sub,idx,map}} (both from an earlier result; actions refuse a t without fp) | {aim:true, pick?} (best candidate in the aim cone)\",\"properties\":{\"focus\":{\"type\":\"boolean\"},\"idx\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535},\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255},\"t\":{\"type\":\"string\"},\"fp\":{\"type\":\"object\"},\"aim\":{\"type\":\"boolean\"},\"pick\":{\"type\":\"string\",\"description\":\"enemy = the best enemy in the aim cone; tab (default) = the Target tab's picker filter; things / enemies / logic / progression / containers / all / notspawned (placed enemies without a body)\"}},\"additionalProperties\":false},\"confirm\":{\"type\":\"boolean\",\"description\":\"true = the second click of the overlay's two-click Really?\"},\"dry_run\":{\"type\":\"boolean\",\"description\":\"true = only report the gate verdict, queue nothing\"}},\"required\":[],\"additionalProperties\":false}" },
            new string[] { "spawn.putback", "ACT", "[\"CONFIRM_MAYBE\",\"DRYRUN\",\"DESTRUCTIVE\",\"FLOW3\"]", "maybe", "3500", "Put a placed enemy spawned early back",
                "{\"type\":\"object\",\"properties\":{\"record\":{\"type\":\"integer\",\"minimum\":1,\"description\":\"record id from spawn.list\"},\"target\":{\"type\":\"object\",\"description\":\"exactly one of {focus:true} (the shared focus = the glowing target; actions act on the focus only) | {idx:N, slot?:S} (placed trigger index on this map) | {t:\\\"0x...\\\", fp:{vt,sub,idx,map}} (both from an earlier result; actions refuse a t without fp) | {aim:true, pick?} (best candidate in the aim cone)\",\"properties\":{\"focus\":{\"type\":\"boolean\"},\"idx\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535},\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255},\"t\":{\"type\":\"string\"},\"fp\":{\"type\":\"object\"},\"aim\":{\"type\":\"boolean\"},\"pick\":{\"type\":\"string\",\"description\":\"enemy = the best enemy in the aim cone; tab (default) = the Target tab's picker filter; things / enemies / logic / progression / containers / all / notspawned (placed enemies without a body)\"}},\"additionalProperties\":false},\"confirm\":{\"type\":\"boolean\",\"description\":\"true = the second click of the overlay's two-click Really?\"},\"dry_run\":{\"type\":\"boolean\",\"description\":\"true = only report the gate verdict, queue nothing\"}},\"required\":[],\"additionalProperties\":false}" },
            new string[] { "test.spawnswitch", "ACT", "[]", "never", "1000", "Selftest only: the fake [Spawn] Enabled master switch",
                "{\"type\":\"object\",\"properties\":{\"on\":{\"type\":\"boolean\"}},\"required\":[\"on\"],\"additionalProperties\":false}" },
            new string[] { "test.sleep", "READ", "[]", "never", "500", "Selftest only: answer after ms (bridge timeout path)",
                "{\"type\":\"object\",\"properties\":{\"ms\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":10000}},\"required\":[\"ms\"],\"additionalProperties\":false}" },
            new string[] { "test.bye", "ACT", "[]", "never", "1000", "Selftest only: the fake game sends rpc.bye and drops the pipe",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}" },
        };

        public FakeGame()
        {
            JValue methods = JValue.NewArray();
            foreach (string[] r in Rows)
            {
                JValue schema = JsonParser.Parse(r[6]);
                schemas[r[0]] = schema;
                JValue row = JValue.NewObject()
                    .Set("name", r[0])
                    .Set("summary", r[5])
                    .Set("desc", "Selftest row for " + r[0] + ". Canned answers only.")
                    .Set("params", r[0] == "focus.get" ? JValue.From(r[6]) : schema)   // one schema as text: both forms must work
                    .Set("result", "see selftest")
                    .Set("thread", "pipe");
                long k;
                if (long.TryParse(r[1], out k)) row.Set("kind", k); else row.Set("kind", r[1]);
                JValue flags = JsonParser.Parse(r[2]);
                row.Set("flags", flags);
                row.Set("confirm", r[3]);
                row.Set("timeoutMs", long.Parse(r[4]));
                row.Set("feature", -1).Set("featureName", "").Set("enabled", true).Set("why", "");
                methods.Add(row);
            }
            describe = JValue.NewObject()
                .Set("proto", 1)
                .Set("methodsHash", "0x5E1F7E57")
                .Set("methods", methods)
                .Set("enums", JValue.NewObject().Set("flows", JsonParser.Parse("{\"3\":\"Game\",\"4\":\"Pause\"}")));
            AddEvent("flow", JValue.NewObject().Set("old", 2).Set("new", 3).Set("oldName", "Loading").Set("newName", "Game"));
            eventTimer = new Timer(delegate (object o)
            {
                AddEvent("action", JValue.NewObject().Set("text", "selftest heartbeat").Set("src", "ui"));
            }, null, 3000, 3000);
        }

        void AddEvent(string kind, JValue fields)
        {
            lock (ringLock)
            {
                JValue e = JValue.NewObject().Set("seq", ++seq).Set("ms", clock.ElapsedMilliseconds).Set("frame", frame).Set("kind", kind);
                foreach (KeyValuePair<string, JValue> m in fields.Members) e.Set(m.Key, m.Value);
                ring.Add(e);
                if (ring.Count > 4096) ring.RemoveAt(0);
            }
        }

        public Stream ConnectMemory()
        {
            Stream a, b;
            DuplexEnd.Create(out a, out b);
            Thread t = new Thread(delegate () { Serve(b); });
            t.IsBackground = true;
            t.Name = "fake-game";
            t.Start();
            return a;
        }

        public void StartNamedPipe(string name)
        {
            Thread t = new Thread(delegate ()
            {
                while (true)
                {
                    NamedPipeServerStream s = null;
                    try
                    {
                        PipeSecurity ps = new PipeSecurity();
                        ps.SetOwner(WindowsIdentity.GetCurrent().User); // like the proxy's O:<user SID> (the client checks it)
                        ps.AddAccessRule(new PipeAccessRule(WindowsIdentity.GetCurrent().User, PipeAccessRights.FullControl, AccessControlType.Allow));
                        s = new NamedPipeServerStream(name, PipeDirection.InOut, 1, PipeTransmissionMode.Byte, PipeOptions.Asynchronous,
                                                      1 << 20, 1 << 20, ps);
                        s.WaitForConnection();
                        Serve(s);
                    }
                    catch (Exception e) { Log.Line("[selftest] fake pipe server: " + e.Message); Thread.Sleep(500); }
                    finally { if (s != null) { try { s.Dispose(); } catch (Exception) { } } }
                }
            });
            t.IsBackground = true;
            t.Name = "fake-game-pipe";
            t.Start();
        }

        void Serve(Stream s)
        {
            object wl = new object();
            bool hello = false;
            byte[] hdr = new byte[12];
            try
            {
                while (true)
                {
                    if (!PipeClient.ReadExact(s, hdr, 0, 12)) return;
                    uint magic = PipeClient.GetU32(hdr, 0), jl = PipeClient.GetU32(hdr, 4), bl = PipeClient.GetU32(hdr, 8);
                    if (magic != PipeClient.Magic || jl == 0 || jl > (1u << 20) || bl != 0) { Log.Line("[selftest] fake: protocol violation"); return; }
                    byte[] jb = new byte[jl];
                    if (!PipeClient.ReadExact(s, jb, 0, (int)jl)) return;
                    JValue msg = JsonParser.ParseUtf8(jb, 0, jb.Length, 64);
                    JValue idv = msg.Get("id");
                    string method = msg.Get("method") != null ? msg.Get("method").AsString("") : "";
                    JValue prms = msg.Get("params") ?? JValue.NewObject();
                    if (idv == null)
                    {
                        if (method != "rpc.client") Log.Line("[selftest] fake got notification " + method + " " + Log.Sanitize(prms.ToJson(), 200));
                        continue;
                    }
                    if (!hello && method != "rpc.hello")
                    {
                        Send(s, wl, Error(idv, -32600, "rpc.hello first", null), null);
                        return;
                    }
                    if (method == "rpc.hello") hello = true;
                    if (method == "test.bye")
                    {
                        Send(s, wl, Result(idv, JValue.NewObject().Set("outcome", "bye")), null);
                        Send(s, wl, JValue.NewObject().Set("jsonrpc", "2.0").Set("method", "rpc.bye")
                                     .Set("params", JValue.NewObject().Set("reason", "selftest test.bye")), null);
                        Thread.Sleep(100);
                        return;
                    }
                    JValue id = idv;
                    string m = method;
                    JValue p = prms;
                    ThreadPool.QueueUserWorkItem(delegate (object o)
                    {
                        byte[] bin;
                        JValue resp = Handle(id, m, p, out bin);
                        try { Send(s, wl, resp, bin); } catch (Exception) { }
                    });
                }
            }
            catch (Exception e) { Log.Line("[selftest] fake game link ended: " + e.Message); }
            finally { try { s.Dispose(); } catch (Exception) { } }
        }

        static void Send(Stream s, object wl, JValue msg, byte[] bin)
        {
            byte[] jb = Encoding.UTF8.GetBytes(msg.ToJson());
            int bl = bin == null ? 0 : bin.Length;
            byte[] f = new byte[12 + jb.Length + bl];
            PipeClient.PutU32(f, 0, PipeClient.Magic);
            PipeClient.PutU32(f, 4, (uint)jb.Length);
            PipeClient.PutU32(f, 8, (uint)bl);
            Buffer.BlockCopy(jb, 0, f, 12, jb.Length);
            if (bl > 0) Buffer.BlockCopy(bin, 0, f, 12 + jb.Length, bl);
            lock (wl) { s.Write(f, 0, f.Length); s.Flush(); }
        }

        static JValue Result(JValue id, JValue r)
        {
            return JValue.NewObject().Set("jsonrpc", "2.0").Set("id", id).Set("result", r);
        }

        static JValue Error(JValue id, int code, string msg, JValue data)
        {
            JValue e = JValue.NewObject().Set("code", code).Set("message", msg);
            if (data != null) e.Set("data", data);
            return JValue.NewObject().Set("jsonrpc", "2.0").Set("id", id).Set("error", e);
        }

        // ---- fake spawner (canned answers shaped like gpig_rpc.cpp's spawn.* results; never shipped logic) ----
        JValue SpawnList()
        {
            JValue recs = JValue.NewArray();
            lock (spawnRecs) { foreach (JValue r in spawnRecs) recs.Add(r.Clone()); }
            return JsonParser.Parse("{\"enabled\":" + (spawnOn ? "true" : "false") + ",\"status\":\"fake\",\"flow\":3,\"inLevel\":true,"
                + "\"classes\":[{\"name\":\"MO_Mouse\",\"typeIdx\":147,\"verdict\":\"OK\",\"gate\":\"ok\",\"blocked\":null,\"spawnable\":" + (spawnOn ? "true" : "false") + "},"
                + "{\"name\":\"MO_ExtractorFan\",\"typeIdx\":68,\"verdict\":\"TWO_CLICK\",\"gate\":\"two_click\",\"blocked\":null,\"spawnable\":" + (spawnOn ? "true" : "false") + "},"
                + "{\"name\":\"MO_ElectricShaver\",\"typeIdx\":72,\"verdict\":\"SQUAD_BLOCK\",\"gate\":\"hard_block\",\"blocked\":\"needs a parent AI_Squad that this level does not have (crash site without one)\",\"spawnable\":false}],"
                + "\"squads\":[],\"recordsMax\":64,\"records\":" + recs.ToJson() + "}");
        }

        JValue SpawnAct(JValue id, string method, JValue p)
        {
            bool confirm = p.Get("confirm") != null && p.Get("confirm").AsBool(false);
            bool dry = p.Get("dry_run") != null && p.Get("dry_run").AsBool(false);
            if (!spawnOn)
                return Error(id, -32008, "the spawner is switched off in the overlay ([Spawn] Enabled = 0): the user turns it on in Settings > Spawn > Enabled",
                    JValue.NewObject().Set("row", "[Spawn] Enabled").Set("why", "the master switch of every spawner action; spawn.list works with it off"));
            if (method == "spawn.create")
            {
                string cls = p.Get("class").IsString ? p.Get("class").Text : "MO_" + p.Get("class").AsLong(0).ToString();
                if (cls == "MO_ElectricShaver")
                    return Error(id, -32006, "spawn MO_ElectricShaver: needs a parent AI_Squad (crash site 0x0056085B)", JValue.NewObject().Set("why", "hard block").Set("op", "spawn MO_ElectricShaver"));
                if (cls == "MO_ExtractorFan" && !confirm)
                    return Error(id, -32002, "two clicks: zero data behaviour unknown", JValue.NewObject().Set("reason", "zero data behaviour unknown").Set("op", "spawn MO_ExtractorFan"));
                if (dry)
                    return Result(id, JValue.NewObject().Set("dryRun", true).Set("op", "spawn " + cls).Set("wouldQueue", true));
                int rec;
                JValue r;
                lock (spawnRecs)
                {
                    rec = ++spawnSerial;
                    r = JsonParser.Parse("{\"record\":" + rec + ",\"kind\":\"class spawn\",\"undo\":\"spawn.despawn\",\"class\":\"" + cls + "\",\"name\":\"" + cls
                        + "\",\"t\":\"0x00AB" + rec.ToString("X4") + "\",\"idx\":0,\"live\":true,\"gone\":false,\"state\":\"Idle\",\"busy\":false,\"dist\":4.5}");
                    spawnRecs.Add(r);
                }
                AddEvent("spawner", JsonParser.Parse("{\"what\":\"spawned\",\"rec\":" + rec + ",\"class\":\"" + cls + "\",\"t\":\"0x00AB" + rec.ToString("X4")
                    + "\",\"idx\":0,\"pos\":[1.5,0,-2.25],\"src\":\"mcp\",\"text\":\"class spawn\"}"));
                return Result(id, JsonParser.Parse("{\"outcome\":\"done\",\"text\":\"sp#" + rec + " Spawn " + cls + "\",\"record\":{\"rec\":" + rec + ",\"class\":\"" + cls
                    + "\",\"target\":{\"t\":\"0x00AB" + rec.ToString("X4") + "\"},\"pos\":[1.5,0,-2.25]},\"log\":[]}"));
            }
            long want = p.Get("record") != null ? p.Get("record").AsLong(0) : (p.Get("target") != null ? spawnSerial : 0);
            lock (spawnRecs)
            {
                JValue hit = null;
                foreach (JValue r in spawnRecs) if (r.Get("record").AsLong(0) == want) hit = r;
                if (hit == null)
                    return Error(id, -32006, "despawn sp#" + want + ": no such record (see the spawned list)", JValue.NewObject().Set("why", "no such record").Set("op", "despawn sp#" + want));
                if (method == "spawn.putback")
                    return Error(id, -32006, "put back sp#" + want + ": sp#" + want + " is an enemy the spawner created: use spawn.despawn",
                        JValue.NewObject().Set("why", "use spawn.despawn").Set("op", "put back sp#" + want));
                if (dry)
                    return Result(id, JValue.NewObject().Set("dryRun", true).Set("record", want).Set("wouldQueue", true));
                spawnRecs.Remove(hit);
                AddEvent("spawner", JsonParser.Parse("{\"what\":\"gone\",\"rec\":" + want + ",\"class\":\"" + hit.Get("class").AsString("") + "\",\"t\":\"" + hit.Get("t").AsString("")
                    + "\",\"idx\":0,\"text\":\"despawned\"}"));
                return Result(id, JValue.NewObject().Set("outcome", "started").Set("text", "despawn started: 0x21 despawn -> r=1")
                    .Set("note", "multi-tick job: follow it with events.poll (kinds job / action / mode / spawner)").Set("log", JValue.NewArray()));
            }
        }

        JValue Handle(JValue id, string method, JValue p, out byte[] bin)
        {
            bin = null;
            Interlocked.Increment(ref frame);
            if (method == "rpc.hello")
            {
                long proto = p.Get("proto") != null ? p.Get("proto").AsLong(0) : 0;
                if (proto != 1) return Error(id, -32600, "proto mismatch", JValue.NewObject().Set("proto", 1));
                return Result(id, JValue.NewObject()
                    .Set("proto", 1).Set("server", "GPigMAN").Set("gpigVersion", "selftest (fake game)")
                    .Set("exeTs", "0x4A27C5EF").Set("pid", Process.GetCurrentProcess().Id)
                    .Set("sigs", JValue.NewArray().Add(0).Add(0)).Set("methodsHash", "0x5E1F7E57")
                    .Set("limits", JValue.NewObject().Set("maxJson", 1048576).Set("maxRespJson", 4194304).Set("maxBin", 16777216))
                    .Set("serverNonce", nonce));
            }
            JValue schema;
            if (!schemas.TryGetValue(method, out schema))
                return Error(id, -32601, "method not found", JValue.NewObject().Set("method", method));
            string verr = SchemaCheck.Validate(schema, p);
            if (verr != null) return Error(id, -32602, "invalid params", JValue.NewObject().Set("why", verr));

            switch (method)
            {
                case "rpc.describe": return Result(id, describe);
                case "status":
                    return Result(id, JValue.NewObject().Set("gpigVersion", "selftest (fake game)").Set("exeTs", "0x4A27C5EF")
                        .Set("selftest", true).Set("mcp", JValue.NewObject().Set("server", true).Set("allowActions", true).Set("rawWrite", false)));
                case "state.get":
                    return Result(id, JValue.NewObject().Set("flow", 3).Set("flowName", "Game").Set("map", "0x01010058")
                        .Set("mapName", "m_04b_pt2 (fake)").Set("frame", frame)
                        .Set("player", JsonParser.Parse("{\"pos\":[1.5,0,-2.25],\"yawDeg\":90,\"hp\":[3,3]}"))
                        .Set("focus", JsonParser.Parse("{\"focused\":false}")));
                case "focus.get": return Result(id, JsonParser.Parse("{\"focused\":false}"));
                case "events.poll":
                    {
                        long since = p.Get("since") != null ? p.Get("since").AsLong(0) : 0;
                        int max = (int)(p.Get("max") != null ? p.Get("max").AsLong(100) : 100);
                        JValue kinds = p.Get("kinds");
                        JValue evs = JValue.NewArray();
                        long head;
                        lock (ringLock)
                        {
                            head = seq;
                            foreach (JValue e in ring)
                            {
                                if (e.Get("seq").AsLong(0) <= since) continue;
                                if (kinds != null && kinds.IsArray && kinds.Count > 0)
                                {
                                    bool hit = false;
                                    foreach (JValue k in kinds.Items) if (k.AsString("") == e.Get("kind").AsString("")) hit = true;
                                    if (!hit) continue;
                                }
                                if (evs.Count >= max) break;
                                evs.Add(e.Clone());
                            }
                        }
                        return Result(id, JValue.NewObject().Set("head", head).Set("dropped", 0).Set("events", evs));
                    }
                case "log.tail":
                    return Result(id, JValue.NewObject().Set("head", 2).Set("dropped", 0)
                        .Set("lines", JsonParser.Parse("[{\"seq\":1,\"text\":\"[MCP] selftest line 1\"},{\"seq\":2,\"text\":\"[MCP] selftest line 2\"}]")));
                case "frame.capture":
                    {
                        int w = (int)(p.Get("width") != null ? p.Get("width").AsLong(960) : 960);
                        int h = Math.Max(1, w * 9 / 16);
                        byte[] px = new byte[w * h * 4];
                        int bar = (frame * 7) % w;
                        for (int y = 0; y < h; y++)
                            for (int x = 0; x < w; x++)
                            {
                                int o = (y * w + x) * 4;
                                px[o] = (byte)(255 * y / h);          // B
                                px[o + 1] = (byte)(255 * x / w);      // G
                                px[o + 2] = (byte)(x >= bar && x < bar + 8 ? 255 : 40); // R
                                px[o + 3] = 0;
                            }
                        bin = px;
                        return Result(id, JValue.NewObject().Set("w", w).Set("h", h).Set("stride", w * 4).Set("format", "BGRX8")
                            .Set("srcW", 3840).Set("srcH", 2160).Set("crop", JValue.Null()).Set("frame", frame).Set("flow", 3)
                            .Set("map", "0x01010058").Set("overlay", p.Get("overlay") != null && p.Get("overlay").AsBool(false))
                            .Set("ms", 1).Set("bin", true));
                    }
                case "entity.message":
                    {
                        string msg = p.Get("msg").IsString ? p.Get("msg").Text : "0x" + p.Get("msg").AsLong(0).ToString("X8");
                        bool known = string.Equals(msg, "0x410800A9", StringComparison.OrdinalIgnoreCase);
                        bool confirm = p.Get("confirm") != null && p.Get("confirm").AsBool(false);
                        bool dry = p.Get("dry_run") != null && p.Get("dry_run").AsBool(false);
                        if (dry)
                            return Result(id, JValue.NewObject().Set("outcome", "dry_run").Set("ok", true)
                                .Set("confirm", known ? "never" : "always").Set("why", known ? "catalog row" : "raw message id"));
                        if (!known && !confirm)
                            return Error(id, -32002, "confirm required", JValue.NewObject().Set("reason", "raw message id (not in the catalog)")
                                .Set("op", "0x48000").Set("target", p.Get("target").Clone()));
                        AddEvent("action", JValue.NewObject().Set("text", "[MCP] sent " + msg).Set("src", "mcp"));
                        return Result(id, JValue.NewObject().Set("outcome", "done").Set("r", 1)
                            .Set("log", JValue.NewArray().Add("[MCP] SEND " + msg + " -> r=1")));
                    }
                case "mem.read":
                    {
                        int len = (int)(p.Get("len") != null ? p.Get("len").AsLong(16) : 16);
                        StringBuilder sb = new StringBuilder();
                        for (int i = 0; i < Math.Min(len, 64); i++) { if (i > 0) sb.Append(' '); sb.Append((i & 0xFF).ToString("X2")); }
                        return Result(id, JValue.NewObject().Set("ok", true).Set("addr", p.Get("addr").Clone()).Set("len", Math.Min(len, 64)).Set("hex", sb.ToString()));
                    }
                case "mem.write":
                    return Error(id, -32008, "raw memory writes are off", JValue.NewObject().Set("row", "[MCP] RawWrite"));
                case "test.spawnswitch":
                    spawnOn = p.Get("on").AsBool(false);
                    return Result(id, JValue.NewObject().Set("outcome", "done").Set("on", spawnOn));
                case "spawn.list":
                    return Result(id, SpawnList());
                case "spawn.create":
                case "spawn.despawn":
                case "spawn.putback":
                    return SpawnAct(id, method, p);
                case "test.sleep":
                    {
                        int ms = (int)p.Get("ms").AsLong(0);
                        Thread.Sleep(ms);
                        return Result(id, JValue.NewObject().Set("slept", ms));
                    }
                default:
                    return Error(id, -32601, "method not found", null);
            }
        }
    }
}
