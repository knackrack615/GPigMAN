// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: the MCP tool set.
// - Generated tools: one per rpc.describe row ("gpig_" + method with '.' -> '_'), schema = the row's schema.
// - Curated tools (bridge-composed, _meta anthropic/alwaysLoad): gpig_status, gpig_observe, gpig_events_poll, gpig_call.
// - The last rpc.describe is cached on disk (describe-cache.json) so the tool list survives game restarts.
// The tool list never depends on live gate state: gates and toggles refuse at call time with isError (D11).
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace GpigMcp
{
    public static class Kinds
    {
        public const int Read = 0, Act = 1, RawRead = 2, RawWrite = 3;

        public const int CONFIRM_MAYBE = 1, CONFIRM_ALWAYS = 2, DESTRUCTIVE = 4, DRYRUN = 8, ALWAYSLOAD = 16,
                         BIGRESULT = 32, FLOW3 = 64, USER_PROMPT = 128;

        public static string Name(int k)
        {
            switch (k)
            {
                case Read: return "READ";
                case Act: return "ACT";
                case RawRead: return "RAW (read)";
                default: return "RAW (write)";
            }
        }

        // Accepts the registry enum as a number (RK_* order) or a name ("READ", "RK_ACT", "raw_write", ...).
        // An unknown kind is treated as RAW_WRITE (the most guarded handling) and logged.
        public static int Parse(JValue v, string method)
        {
            if (v != null)
            {
                long n;
                if (v.TryGetLong(out n) && n >= 0 && n <= 3) return (int)n;
                if (v.IsString)
                {
                    string s = v.Text.ToUpperInvariant().Replace('-', '_').Replace(' ', '_');
                    if (s.StartsWith("RK_", StringComparison.Ordinal)) s = s.Substring(3);
                    switch (s)
                    {
                        case "READ": return Read;
                        case "ACT": case "ACTION": return Act;
                        case "RAW_READ": case "RAWREAD": return RawRead;
                        case "RAW_WRITE": case "RAWWRITE": return RawWrite;
                    }
                }
            }
            Log.Line("[tools] method " + method + ": unknown kind " + (v != null ? v.ToJson() : "(missing)") + ", treated as RAW (write)");
            return RawWrite;
        }

        public static int ParseFlags(JValue v)
        {
            if (v == null) return 0;
            long n;
            if (v.TryGetLong(out n)) return (int)(n & 0xFFFF);
            int f = 0;
            if (v.IsArray)
            {
                foreach (JValue it in v.Items)
                {
                    if (!it.IsString) continue;
                    string s = it.Text.ToUpperInvariant().Replace('-', '_');
                    if (s.StartsWith("RF_", StringComparison.Ordinal)) s = s.Substring(3);
                    switch (s)
                    {
                        case "CONFIRM_MAYBE": f |= CONFIRM_MAYBE; break;
                        case "CONFIRM_ALWAYS": f |= CONFIRM_ALWAYS; break;
                        case "DESTRUCTIVE": f |= DESTRUCTIVE; break;
                        case "DRYRUN": case "DRY_RUN": f |= DRYRUN; break;
                        case "ALWAYSLOAD": case "ALWAYS_LOAD": f |= ALWAYSLOAD; break;
                        case "BIGRESULT": case "BIG_RESULT": f |= BIGRESULT; break;
                        case "FLOW3": f |= FLOW3; break;
                        case "USER_PROMPT": case "USERPROMPT": f |= USER_PROMPT; break;
                    }
                }
            }
            return f;
        }
    }

    public sealed class ToolDef
    {
        public string Name = "";
        public string Method;          // pipe method (null for curated tools)
        public string Curated;         // "status" | "observe" | "events" | "call" | null
        public int Kind;
        public int Flags;
        public string Confirm = "never";
        public string Feature = "";
        public int TimeoutMs = 5000;
        public JValue Schema;          // inputSchema exactly as listed
        public JValue Entry;           // the tools/list entry
    }

    public sealed class ToolCatalog
    {
        readonly Config cfg;
        readonly string cachePath;
        readonly object sync = new object();
        static readonly object cacheLock = new object();
        List<ToolDef> tools = new List<ToolDef>();
        Dictionary<string, ToolDef> byName = new Dictionary<string, ToolDef>(StringComparer.Ordinal);
        Dictionary<string, ToolDef> byMethod = new Dictionary<string, ToolDef>(StringComparer.Ordinal);
        public string MethodsHash = "";
        public string GpigVersion = "";
        public string Source = "none";        // none | cache | live
        public DateTime DescribeUtc = DateTime.MinValue;
        public int Rows;
        public bool Served;                   // a tools/list was answered from the current set

        public const string CuratedStatus = "gpig_status", CuratedObserve = "gpig_observe",
                            CuratedEvents = "gpig_events_poll", CuratedCall = "gpig_call";

        public ToolCatalog(Config c, string cacheFile)
        {
            cfg = c;
            cachePath = cacheFile;
            Build(null);
        }

        public void LoadCache()
        {
            try
            {
                if (!File.Exists(cachePath)) { Log.Line("[tools] no describe cache yet: only the 4 curated tools until the game connects"); return; }
                byte[] b = File.ReadAllBytes(cachePath);
                JValue c = JsonParser.ParseUtf8(b, 0, b.Length, JsonParser.DefaultMaxDepth);
                JValue d = c.Get("describe");
                if (d == null || !d.IsObject) { Log.Line("[tools] describe cache has no 'describe' object: ignored"); return; }
                Build(d);
                lock (sync)
                {
                    JValue mh = c.Get("methodsHash"), gv = c.Get("gpigVersion"), at = c.Get("savedUtc");
                    MethodsHash = mh != null ? mh.AsString("") : "";
                    GpigVersion = gv != null ? gv.AsString("") : "";
                    DateTime t;
                    if (at != null && DateTime.TryParse(at.AsString(""), CultureInfo.InvariantCulture,
                                                        DateTimeStyles.AdjustToUniversal | DateTimeStyles.AssumeUniversal, out t))
                        DescribeUtc = t;
                    Source = "cache";
                }
                Log.Line("[tools] tool list from describe cache: " + Rows + " rows, methodsHash " + MethodsHash + ", GPigMAN " + GpigVersion);
            }
            catch (Exception e) { Log.Line("[tools] describe cache unreadable (" + e.Message + "): ignored"); }
        }

        // Called after each successful hello + rpc.describe.
        public void Update(JValue describe, JValue hello)
        {
            string newHash = Str(describe.Get("methodsHash"));
            if (newHash.Length == 0 && hello != null) newHash = Str(hello.Get("methodsHash"));
            string newVer = hello != null ? Str(hello.Get("gpigVersion")) : "";
            bool changed;
            lock (sync) changed = newHash != MethodsHash || newVer != GpigVersion;
            Build(describe);
            lock (sync)
            {
                if (changed && Served && Source != "none")
                    Log.Line("[tools] the game's method set changed (" + MethodsHash + " -> " + newHash
                             + "): reconnect the MCP client to load the new tool list");
                MethodsHash = newHash;
                GpigVersion = newVer;
                DescribeUtc = DateTime.UtcNow;
                Source = "live";
            }
            try
            {
                JValue c = JValue.NewObject()
                    .Set("savedUtc", DateTime.UtcNow.ToString("o", CultureInfo.InvariantCulture))
                    .Set("methodsHash", newHash)
                    .Set("gpigVersion", newVer)
                    .Set("describe", describe);
                lock (cacheLock)
                {
                    string tmp = cachePath + ".tmp";
                    File.WriteAllText(tmp, c.ToJson(), new UTF8Encoding(false));
                    if (File.Exists(cachePath)) File.Delete(cachePath);
                    File.Move(tmp, cachePath);
                }
            }
            catch (Exception e) { Log.Line("[tools] cannot write the describe cache: " + e.Message); }
        }

        static string Str(JValue v)
        {
            if (v == null) return "";
            if (v.IsString) return v.Text;
            if (v.IsNumber) return v.Text;
            return "";
        }

        public ToolDef Find(string name)
        {
            lock (sync) { ToolDef t; return byName.TryGetValue(name, out t) ? t : null; }
        }

        public ToolDef FindMethod(string method)
        {
            lock (sync) { ToolDef t; return byMethod.TryGetValue(method, out t) ? t : null; }
        }

        public JValue ToolsListJson()
        {
            JValue arr = JValue.NewArray();
            lock (sync)
            {
                foreach (ToolDef t in tools) arr.Add(t.Entry);
                Served = true;
            }
            return JValue.NewObject().Set("tools", arr);
        }

        public JValue StatusJson()
        {
            lock (sync)
            {
                JValue o = JValue.NewObject()
                    .Set("source", Source)
                    .Set("rows", Rows)
                    .Set("tools", tools.Count)
                    .Set("methodsHash", MethodsHash)
                    .Set("gpigVersion", GpigVersion);
                if (DescribeUtc != DateTime.MinValue) o.Set("ageS", (long)(DateTime.UtcNow - DescribeUtc).TotalSeconds);
                return o;
            }
        }

        // ---- building ----

        void Build(JValue describe)
        {
            List<ToolDef> list = new List<ToolDef>();
            Dictionary<string, ToolDef> names = new Dictionary<string, ToolDef>(StringComparer.Ordinal);
            Dictionary<string, ToolDef> methods = new Dictionary<string, ToolDef>(StringComparer.Ordinal);
            foreach (ToolDef c in CuratedTools()) { list.Add(c); names[c.Name] = c; }

            List<ToolDef> gen = new List<ToolDef>();
            int rows = 0;
            JValue ms = describe != null ? describe.Get("methods") : null;
            if (ms != null && ms.IsArray)
            {
                foreach (JValue m in ms.Items)
                {
                    ToolDef t = FromRow(m);
                    if (t == null) continue;
                    if (methods.ContainsKey(t.Method)) { Log.Line("[tools] duplicate method row " + t.Method + " ignored"); continue; }
                    rows++;
                    methods[t.Method] = t;
                    if (t.Entry == null) continue;             // only reachable via gpig_call (name too long)
                    if (names.ContainsKey(t.Name)) continue;   // curated tool of the same name wraps this row
                    gen.Add(t);
                }
            }
            gen.Sort(delegate (ToolDef a, ToolDef b) { return string.CompareOrdinal(a.Name, b.Name); });
            foreach (ToolDef t in gen)
            {
                if (names.ContainsKey(t.Name)) { Log.Line("[tools] tool name collision " + t.Name + " (" + t.Method + ") ignored"); continue; }
                names[t.Name] = t;
                list.Add(t);
            }
            lock (sync)
            {
                tools = list;
                byName = names;
                byMethod = methods;
                Rows = rows;
            }
        }

        static bool ValidMethodName(string s)
        {
            if (s.Length == 0 || s.Length > 48) return false;
            foreach (char c in s)
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_')) return false;
            return true;
        }

        ToolDef FromRow(JValue m)
        {
            if (m == null || !m.IsObject) return null;
            string method = Str(m.Get("name"));
            if (!ValidMethodName(method)) { Log.Line("[tools] describe row with a bad name '" + Log.Sanitize(method, 60) + "' ignored"); return null; }
            if (method == "rpc.hello") return null;
            string tool = "gpig_" + method.Replace('.', '_');
            if (tool.Length > 40) { Log.Line("[tools] method " + method + ": tool name over 40 characters, only reachable via gpig_call"); tool = null; }

            JValue ps = m.Get("params");
            JValue schema = null;
            if (ps != null && ps.IsObject) schema = ps.Clone();
            else if (ps != null && ps.IsString)
            {
                try { schema = JsonParser.Parse(ps.Text); }
                catch (JsonException e) { Log.Line("[tools] method " + method + ": params schema does not parse (" + e.Message + ")"); }
            }
            if (schema == null || !schema.IsObject || Str(schema.Get("type")) != "object")
            {
                Log.Line("[tools] method " + method + ": no usable object schema, row ignored");
                return null;
            }

            ToolDef t = new ToolDef();
            t.Method = method;
            t.Name = tool ?? ("(" + method + ")");
            t.Kind = Kinds.Parse(m.Get("kind"), method);
            t.Flags = Kinds.ParseFlags(m.Get("flags"));
            if (t.Kind == Kinds.RawWrite) t.Flags |= Kinds.USER_PROMPT | Kinds.DESTRUCTIVE;
            string conf = Str(m.Get("confirm"));
            if (conf != "never" && conf != "maybe" && conf != "always")
                conf = (t.Flags & Kinds.CONFIRM_ALWAYS) != 0 ? "always" : (t.Flags & Kinds.CONFIRM_MAYBE) != 0 ? "maybe" : "never";
            t.Confirm = conf;
            string feat = Str(m.Get("featureName"));
            if (feat.Length == 0) feat = Str(m.Get("feature"));
            if (feat == "-1") feat = "";
            t.Feature = feat;
            long to = m.Get("timeoutMs") != null ? m.Get("timeoutMs").AsLong(0) : 0;
            t.TimeoutMs = to > 0 && to <= 60000 ? (int)to : 5000;

            if (method == "frame.capture") schema = AddImageExtras(schema);
            t.Schema = schema;
            if (tool == null) { t.Entry = null; return t; }

            string summary = Log.Sanitize(Str(m.Get("summary")), 100);
            string desc = Log.Sanitize2(Str(m.Get("desc")), 3000);
            StringBuilder d = new StringBuilder();
            d.Append(summary.Length > 0 ? summary : method);
            if (desc.Length > 0) d.Append('\n').Append(desc);
            d.Append("\nKind: ").Append(Kinds.Name(t.Kind)).Append(". Confirm: ").Append(t.Confirm)
             .Append(". Gate: ").Append(t.Feature.Length > 0 ? t.Feature : "none").Append('.');
            if (t.Kind == Kinds.Act) d.Append(" Runs on the game tick; check the outcome and gpig_events_poll.");
            if (t.Kind == Kinds.RawWrite) d.Append(" Needs the user's in-game [MCP] RawWrite toggle; the user approves every call.");
            if (method == "frame.capture")
                d.Append("\nBridge extras: format jpeg|png (default ").Append(cfg.ImageFormat).Append("), quality 40..95 (default ")
                 .Append(cfg.ImageQuality).Append("). Width defaults to ").Append(cfg.MaxImageWidth).Append(" px.");
            string description = d.ToString();
            if (description.Length > 4000) description = description.Substring(0, 4000);

            JValue ann = JValue.NewObject();
            ann.Set("title", summary.Length > 0 ? summary : method);
            if (t.Kind == Kinds.Read || t.Kind == Kinds.RawRead)
            {
                ann.Set("readOnlyHint", true);
                ann.Set("openWorldHint", false);
            }
            else
            {
                ann.Set("readOnlyHint", false);
                ann.Set("destructiveHint", (t.Flags & Kinds.DESTRUCTIVE) != 0);
                ann.Set("idempotentHint", false);
                ann.Set("openWorldHint", false);
            }
            JValue meta = JValue.NewObject();
            bool prompt = (t.Flags & Kinds.USER_PROMPT) != 0 || (cfg.PromptOnActions && t.Kind == Kinds.Act);
            if (prompt) meta.Set("anthropic/requiresUserInteraction", true);
            if ((t.Flags & Kinds.BIGRESULT) != 0) meta.Set("anthropic/maxResultSizeChars", 200000);
            if ((t.Flags & Kinds.ALWAYSLOAD) != 0) meta.Set("anthropic/alwaysLoad", true);

            JValue entry = JValue.NewObject()
                .Set("name", tool)
                .Set("title", summary.Length > 0 ? summary : method)
                .Set("description", description)
                .Set("inputSchema", schema)
                .Set("annotations", ann);
            if (meta.Count > 0) entry.Set("_meta", meta);
            t.Entry = entry;
            return t;
        }

        JValue AddImageExtras(JValue schema)
        {
            JValue s = schema.Clone();
            JValue props = s.Get("properties");
            if (props == null || !props.IsObject) { props = JValue.NewObject(); s.Set("properties", props); }
            props.Set("format", JsonParser.Parse("{\"type\":\"string\",\"enum\":[\"jpeg\",\"png\"],\"description\":\"Image encoding done by the bridge (default "
                                                 + cfg.ImageFormat + ").\"}"));
            props.Set("quality", JsonParser.Parse("{\"type\":\"integer\",\"minimum\":40,\"maximum\":95,\"description\":\"JPEG quality (default "
                                                  + cfg.ImageQuality.ToString(CultureInfo.InvariantCulture) + ").\"}"));
            return s;
        }

        List<ToolDef> CuratedTools()
        {
            List<ToolDef> l = new List<ToolDef>();
            l.Add(Curated(CuratedStatus, "status", "Link health: bridge, pipe, game, features (works without the game)",
                "Bridge state (version, bind, sessions, describe cache) plus the game's 'status' (GPigMAN version, signatures, "
                + "feature gates with reasons, overlay, [MCP] toggles, cached flow/map, message tap) when the game is connected. "
                + "Use it when another tool says GAME_NOT_CONNECTED or a gate refuses.",
                "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}", true));
            l.Add(Curated(CuratedObserve, "observe", "What is happening now: screenshot + state + focus + new events",
                "One call that returns the current frame (image, overlay hidden) and a compact text block: state.get (flow, map, "
                + "player, focus, jobs, camera), focus.get, and the events since your last observe/events_poll (flow/map/focus/action/job/"
                + "mode/death/spawn/spawner...). Start here. image:false skips the screenshot. Parts that fail (e.g. capture while loading) are "
                + "reported inline, the rest is still returned.",
                "{\"type\":\"object\",\"properties\":{"
                + "\"image\":{\"type\":\"boolean\",\"description\":\"false = no screenshot (default true)\"},"
                + "\"width\":{\"type\":\"integer\",\"minimum\":64,\"maximum\":1920,\"description\":\"screenshot width in px (default "
                + cfg.MaxImageWidth.ToString(CultureInfo.InvariantCulture) + ")\"},"
                + "\"format\":{\"type\":\"string\",\"enum\":[\"jpeg\",\"png\"]},"
                + "\"quality\":{\"type\":\"integer\",\"minimum\":40,\"maximum\":95},"
                + "\"events_max\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":200,\"description\":\"max events listed (default 50)\"}"
                + "},\"additionalProperties\":false}", true));
            l.Add(Curated(CuratedEvents, "events", "Wait for and read game events (flow/map/focus/action/job/mode/death/spawn/spawner/...)",
                "Reads the game's event ring (events.poll). Without 'since' it continues from your session cursor (shared with "
                + "gpig_observe) and advances it. wait_ms (0..10000) re-polls every 100 ms until an event arrives: use it after an "
                + "action that answered outcome 'started'. Returns events with seq > since; 'dropped' counts events lost to ring overflow.",
                "{\"type\":\"object\",\"properties\":{"
                + "\"since\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"last seq you have seen; omit to use the session cursor\"},"
                + "\"kinds\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"maxItems\":16,\"description\":\"filter, e.g. [\\\"flow\\\",\\\"job\\\"]\"},"
                + "\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":500},"
                + "\"wait_ms\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":10000}"
                + "},\"additionalProperties\":false}", true));
            l.Add(Curated(CuratedCall, "call", "Call any GPigMAN registry method by name (generic escape hatch)",
                "Forwards {method, params} to the game's method registry, including methods added after this tool list was loaded "
                + "(gpig_rpc_describe lists them). Same gates, confirm rules and logging as the dedicated tools. Raw memory writes "
                + "are refused here: use gpig_mem_write, which asks the user on every call.",
                "{\"type\":\"object\",\"properties\":{"
                + "\"method\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":64,\"description\":\"registry method, e.g. entity.get\"},"
                + "\"params\":{\"type\":\"object\",\"description\":\"method parameters (see its schema in rpc.describe)\"}"
                + "},\"required\":[\"method\"],\"additionalProperties\":false}", false));
            return l;
        }

        ToolDef Curated(string name, string id, string title, string desc, string schema, bool readOnly)
        {
            ToolDef t = new ToolDef();
            t.Name = name;
            t.Curated = id;
            t.Kind = readOnly ? Kinds.Read : Kinds.Act;
            t.Schema = JsonParser.Parse(schema);
            JValue ann = JValue.NewObject().Set("title", title);
            if (readOnly) { ann.Set("readOnlyHint", true); ann.Set("openWorldHint", false); }
            else
            {
                ann.Set("readOnlyHint", false);
                ann.Set("destructiveHint", true);
                ann.Set("idempotentHint", false);
                ann.Set("openWorldHint", false);
            }
            JValue meta = JValue.NewObject().Set("anthropic/alwaysLoad", true);
            if (id == "observe" || id == "events" || id == "call") meta.Set("anthropic/maxResultSizeChars", 200000);
            t.Entry = JValue.NewObject()
                .Set("name", name)
                .Set("title", title)
                .Set("description", title + "\n" + desc)
                .Set("inputSchema", t.Schema)
                .Set("annotations", ann)
                .Set("_meta", meta);
            return t;
        }

        public const string Instructions =
            "GPigMAN is the in-game manipulation/debug utility of G-Force (PC), living in the game's d3d9 proxy. This server links you "
            + "to the running game: observe it, inspect entities (triggers), run the same gated actions as the overlay, and read memory.\n"
            + "- Observe first: gpig_observe (screenshot + state + focus + new events) or gpig_status (link and feature health). "
            + "When the game is closed, tools answer GAME_NOT_CONNECTED.\n"
            + "- Targets (entity tools) are exactly one of: {\"focus\":true} (the shared focus = the glowing target; every action needs it: focus.set first), {\"idx\":N,\"slot\":S?} (placed trigger "
            + "index on the current map), {\"t\":\"0x...\",\"fp\":{...}} (pointer + fingerprint from an earlier result; action tools "
            + "refuse a t without its fp), "
            + "{\"aim\":true} (best aim candidate).\n"
            + "- Addresses and hashes are hex strings like \"0x0091385C\"; inputs accept hex strings or integers.\n"
            + "- Actions run on the game tick: flow 3 = Game only (4 = Pause is refused with WRONG_STATE). Use dry_run:true to "
            + "preview the gate verdict. CONFIRM_REQUIRED means the overlay would ask 'Really?': re-call with confirm:true only if the "
            + "reason fits what the user asked. Jobs that answer outcome 'started' continue over several ticks: follow them with "
            + "gpig_events_poll (wait_ms).\n"
            + "- TIMEOUT with ran:false means nothing ran, and nothing runs later.\n"
            + "- Raw memory: mem.read/mem.find/mem.regions/mem.rtti are read-only. mem.write needs the user's in-game [MCP] RawWrite "
            + "toggle, confirm:true and the user's approval on every call.\n"
            + "- Never work around a refused gate or a disabled toggle: report it. The user controls the [MCP] rows in the overlay "
            + "Settings tab; you cannot change them. Every action is logged in the game's Action log with source [MCP].\n"
            + "- settings.set changes only tuning rows (settings.get marks them assistant:true); safety, logging, [MCP] and [Spawn] rows are user-only.\n"
            + "- Spawner: gpig_spawn_list (read) shows the enemy classes (gate ok / two_click / hard_block), the spawned records and the user's "
            + "[Spawn] Enabled master switch. gpig_spawn_create / _despawn / _putback work only while that switch is on and in flow 3 "
            + "(DISABLED_BY_USER otherwise: report it, only the user can turn it on). Events: kind spawner.\n"
            + "- gpig_call(method, params) reaches any registry method (gpig_rpc_describe lists them), except raw writes.";
    }

    // Per-call context (cancellation + logging).
    public sealed class CallContext
    {
        public Session Sess;
        public string RequestKey = "";
        public volatile bool Cancelled;
        public readonly List<int> PipeIds = new List<int>();
        public string LogArgs = "";
        public string Outcome = "";

        public void Track(PendingCall pc)
        {
            lock (PipeIds) PipeIds.Add(pc.Id);
        }
    }

    public sealed class ToolRunner
    {
        readonly Config cfg;
        readonly PipeClient pipe;
        readonly ToolCatalog catalog;
        readonly Guard guard;
        public Func<JValue> BridgeStatus;   // provided by McpServer

        public ToolRunner(Config c, PipeClient p, ToolCatalog cat, Guard g)
        {
            cfg = c; pipe = p; catalog = cat; guard = g;
        }

        // ---- result helpers ----

        public static JValue TextResult(string text, bool isError)
        {
            JValue content = JValue.NewArray();
            content.Add(JValue.NewObject().Set("type", "text").Set("text", text));
            return JValue.NewObject().Set("content", content).Set("isError", isError);
        }

        public static string ErrName(int code)
        {
            switch (code)
            {
                case -32700: return "PARSE_ERROR";
                case -32600: return "INVALID_REQUEST";
                case -32601: return "METHOD_NOT_FOUND";
                case -32602: return "INVALID_PARAMS";
                case -32603: return "INTERNAL";
                case -32001: return "FEATURE_DISABLED";
                case -32002: return "CONFIRM_REQUIRED";
                case -32003: return "WRONG_STATE";
                case -32004: return "TARGET_INVALID";
                case -32005: return "TIMEOUT";
                case -32006: return "REFUSED";
                case -32007: return "BUSY";
                case -32008: return "DISABLED_BY_USER";
                case -32009: return "MEMORY_FAULT";
                case -32010: return "SERVER_STOPPING";
                case -32011: return "EXCEPTION";
                case -32012: return "EXPIRED";
                default: return "ERROR";
            }
        }

        static string Cap(string s, int max)
        {
            if (s == null) return "";
            return s.Length <= max ? s : s.Substring(0, max) + "\n[truncated: " + s.Length + " characters; narrow the query (max/offset/filters)]";
        }

        string NotConnectedText()
        {
            string le = pipe.LastError;
            return "GAME_NOT_CONNECTED: no GPigMAN pipe (is G-Force running with [MCP] Server=1 in the overlay Settings?) last error: "
                   + (string.IsNullOrEmpty(le) ? "none" : le);
        }

        // Error text for a failed pipe call; null when the call succeeded.
        string ErrorText(PipeResult r)
        {
            if (r.TransportError != null)
            {
                if (r.BridgeTimeout)
                    return "TIMEOUT after " + r.ElapsedMs + " ms: the game did not answer (paused, loading or minimised?). "
                           + "Run state unknown: the bridge sent rpc.cancel; a late answer is recorded in gpigmcp.log. "
                           + "Check gpig_events_poll before repeating an action.";
                if (r.TransportError.StartsWith("GAME_NOT_CONNECTED", StringComparison.Ordinal))
                {
                    string t = NotConnectedText();
                    if (r.TransportError.Length > "GAME_NOT_CONNECTED".Length) t += "\n" + r.TransportError;
                    return t;
                }
                return r.TransportError;
            }
            if (r.Ok) return null;
            if (r.Code == -32601)
                return "METHOD_NOT_FOUND (-32601): method not in this proxy version (tool list stale?): run /mcp reconnect. " + r.Message;
            StringBuilder sb = new StringBuilder();
            sb.Append(ErrName(r.Code)).Append(" (").Append(r.Code.ToString(CultureInfo.InvariantCulture)).Append("): ").Append(r.Message);
            if (r.Data != null && !r.Data.IsNull) sb.Append('\n').Append(Cap(r.Data.ToJson(), 4000));
            if (r.Code == -32002) sb.Append("\nRe-call with confirm:true if this is intended.");
            if (r.Code == -32005 && r.Data != null && r.Data.IsObject)
            {
                JValue ran = r.Data.Get("ran");
                if (ran != null && ran.IsBool && !ran.BoolValue)
                {
                    JValue st = r.Data.Get("stage");
                    sb.Append("\nNot run (ran:false").Append(st != null && st.IsString ? ", stage " + st.Text : "").Append("): nothing will run later.");
                }
            }
            return Cap(sb.ToString(), 8000);
        }

        // Builds MCP content for a successful pipe result (image + meta when a frame is attached).
        JValue SuccessResult(PipeResult r, string fmt, int quality, string note)
        {
            JValue res = r.Result ?? JValue.Null();
            JValue binFlag = res.IsObject ? res.Get("bin") : null;
            if (binFlag != null && binFlag.AsBool(false) && (r.Bin == null || r.Bin.Length == 0))
                return TextResult("NO_PIXELS: the game declared a binary payload but sent none\n" + Cap(res.ToJson(), 4000), true);
            if (r.Bin != null && r.Bin.Length > 0 && res.IsObject)
            {
                JValue img;
                string meta;
                string err = EncodeFrame(res, r.Bin, fmt, quality, out img, out meta);
                if (err != null) return TextResult("IMAGE_ENCODE_FAILED: " + err + "\n" + Cap(res.ToJson(), 4000), true);
                JValue content = JValue.NewArray();
                content.Add(img);
                content.Add(JValue.NewObject().Set("type", "text").Set("text", meta + (note != null ? "\n" + note : "")));
                return JValue.NewObject().Set("content", content).Set("isError", false);
            }
            string text = Cap(JsonWriter.WriteTopLines(res), 1000000);
            if (note != null) text += "\n" + note;
            return TextResult(text, false);
        }

        string EncodeFrame(JValue res, byte[] bin, string fmt, int quality, out JValue img, out string metaText)
        {
            img = null; metaText = "";
            string format = res.Get("format") != null ? res.Get("format").AsString("") : "";
            if (format.Length > 0 && format != "BGRX8") return "unsupported pixel format '" + Log.Sanitize(format, 20) + "'";
            long w = res.Get("w") != null ? res.Get("w").AsLong(0) : 0;
            long h = res.Get("h") != null ? res.Get("h").AsLong(0) : 0;
            long stride = res.Get("stride") != null ? res.Get("stride").AsLong(w * 4) : w * 4;
            if (w <= 0 || h <= 0 || w > ImageEnc.MaxSide || h > ImageEnc.MaxSide || stride <= 0 || stride > 4 * ImageEnc.MaxSide)
                return "bad frame geometry w=" + w + " h=" + h + " stride=" + stride;
            byte[] enc;
            int ow, oh;
            string err = ImageEnc.Encode(bin, (int)w, (int)h, (int)stride, fmt, quality, cfg.ImageWidthCap, out enc, out ow, out oh);
            if (err != null) return err;
            string mime = fmt == "png" ? "image/png" : "image/jpeg";
            img = JValue.NewObject().Set("type", "image").Set("data", Convert.ToBase64String(enc)).Set("mimeType", mime);
            JValue meta = res.Clone();
            meta.Remove("bin");
            meta.Set("encoded", JValue.NewObject().Set("mime", mime).Set("w", ow).Set("h", oh).Set("bytes", enc.Length));
            metaText = JsonWriter.WriteTopLines(meta);
            return null;
        }

        static string ArgHash(JValue args)
        {
            using (SHA256 sha = SHA256.Create())
            {
                byte[] h = sha.ComputeHash(Encoding.UTF8.GetBytes(args.ToJson()));
                StringBuilder sb = new StringBuilder("sha256:");
                for (int i = 0; i < 6; i++) sb.Append(h[i].ToString("x2"));
                return sb.ToString();
            }
        }

        bool RateOk(ToolDef row, string method, out string busy)
        {
            busy = null;
            int ms;
            if (row != null && (row.Kind == Kinds.Act) && !guard.ActBucket.Take(out ms))
            { busy = "BUSY (bridge rate limit, actions 5/s): retry in " + ms + " ms"; return false; }
            if (row != null && row.Kind == Kinds.RawWrite && !guard.MemWriteBucket.Take(out ms))
            { busy = "BUSY (bridge rate limit, mem.write 2/s): retry in " + ms + " ms"; return false; }
            if (method == "frame.capture" && !guard.CaptureBucket.Take(out ms))
            { busy = "BUSY (bridge rate limit, frame.capture 2/s): retry in " + ms + " ms"; return false; }
            return true;
        }

        void NotifyTool(CallContext ctx, string tool)
        {
            if (ctx.Sess == null) return;
            ctx.Sess.MarkTool(tool);
            pipe.Notify("rpc.client", ctx.Sess.ClientNotice("session", tool, cfg));
        }

        // ---- entry ----

        public JValue Call(CallContext ctx, ToolDef t, JValue args)
        {
            if (t.Curated == "status") { ctx.LogArgs = "{}"; return RunStatus(ctx); }
            if (t.Curated == "observe") { ctx.LogArgs = args.ToJson(); return RunObserve(ctx, args); }
            if (t.Curated == "events") { ctx.LogArgs = args.ToJson(); return RunEvents(ctx, args); }
            if (t.Curated == "call") return RunCall(ctx, args);
            return RunRow(ctx, t, args, t.Name, true);
        }

        JValue RunRow(CallContext ctx, ToolDef row, JValue args, string toolLabel, bool validate)
        {
            string method = row.Method;
            bool loud = row.Kind != Kinds.Read && row.Kind != Kinds.RawRead;
            // review 2026-11-10: the log line names the registry method too (gpig_call used to log only its inner params)
            ctx.LogArgs = "method=" + method + " " + (loud ? Log.Sanitize(args.ToJson(), 2000) : ArgHash(args));
            if (validate)
            {
                string verr = SchemaCheck.Validate(row.Schema, args);
                if (verr != null) { ctx.Outcome = "invalid-args"; return TextResult("INVALID_ARGUMENTS for " + toolLabel + ":\n" + verr, true); }
            }
            string busy;
            if (!RateOk(row, method, out busy)) { ctx.Outcome = "busy"; return TextResult(busy, true); }
            if (!pipe.Ready) { ctx.Outcome = "offline"; return TextResult(NotConnectedText(), true); }

            JValue fwd = args.Clone();
            string fmt = cfg.ImageFormat;
            int quality = cfg.ImageQuality;
            string note = null;
            if (method == "frame.capture")
            {
                JValue f = fwd.Get("format");
                if (f != null && f.IsString) fmt = f.Text == "png" ? "png" : "jpeg";
                JValue q = fwd.Get("quality");
                long qv;
                if (q != null && q.TryGetLong(out qv)) quality = (int)Math.Max(40, Math.Min(95, qv));
                fwd.Remove("format");
                fwd.Remove("quality");
                JValue wv = fwd.Get("width");
                long w;
                if (wv == null || !wv.TryGetLong(out w)) fwd.Set("width", cfg.MaxImageWidth);
                else if (w > cfg.ImageWidthCap) { fwd.Set("width", cfg.ImageWidthCap); note = "(width clamped to ImageWidthCap " + cfg.ImageWidthCap + ")"; }
            }

            NotifyTool(ctx, toolLabel);
            PendingCall pc = pipe.Begin(method, fwd, row.TimeoutMs + 1500);
            ctx.Track(pc);
            PipeResult r = pc.Wait();
            string et = ErrorText(r);
            if (et != null)
            {
                ctx.Outcome = r.TransportError != null ? (r.BridgeTimeout ? "bridge-timeout" : "offline") : ErrName(r.Code) + " " + r.Code;
                return TextResult(et, true);
            }
            ctx.Outcome = "ok #" + r.PipeId + " " + r.ElapsedMs + " ms";
            return SuccessResult(r, fmt, quality, note);
        }

        // ---- gpig_call ----

        JValue RunCall(CallContext ctx, JValue args)
        {
            ctx.LogArgs = Log.Sanitize(args.ToJson(), 2000);
            ctx.Outcome = "refused";
            string verr = SchemaCheck.Validate(catalog.Find(ToolCatalog.CuratedCall).Schema, args);
            if (verr != null) { ctx.Outcome = "invalid-args"; return TextResult("INVALID_ARGUMENTS for gpig_call:\n" + verr, true); }
            JValue mv = args.Get("method");
            string method = mv != null ? mv.AsString("") : "";
            JValue prms = args.Get("params") ?? JValue.NewObject();
            if (!prms.IsObject) return TextResult("INVALID_ARGUMENTS: params must be an object", true);
            if (method == "rpc.hello" || method.StartsWith("rpc.client", StringComparison.Ordinal)
                || method == "rpc.cancel" || method == "rpc.bye")
                return TextResult("REFUSED: " + Log.Sanitize(method, 64) + " is bridge-internal", true);
            ToolDef row = catalog.FindMethod(method);
            if (row == null && pipe.Ready)
            {
                // Rows added after our last describe: refresh once, then decide with the fresh row.
                PipeResult d = pipe.Call("rpc.describe", JValue.NewObject(), 6500);
                if (d.Ok && d.Result != null && d.Result.IsObject) catalog.Update(d.Result, pipe.Hello);
                row = catalog.FindMethod(method);
            }
            if (row == null)
            {
                if (!pipe.Ready) { ctx.Outcome = "offline"; return TextResult(NotConnectedText(), true); }
                ctx.Outcome = "unknown-method";
                return TextResult("METHOD_NOT_FOUND: '" + Log.Sanitize(method, 64) + "' is not in the game's registry (see gpig_rpc_describe)", true);
            }
            string dedicated = row.Entry != null ? "its dedicated tool " + row.Name : "a dedicated tool (none listed: name too long)";
            if (row.Kind == Kinds.RawWrite || (row.Flags & Kinds.USER_PROMPT) != 0)
                return TextResult("REFUSED: " + method + " asks the user on every call; use " + dedicated + " instead of gpig_call", true);
            if (cfg.PromptOnActions && row.Kind == Kinds.Act)
                return TextResult("REFUSED: PromptOnActions=1 in gpigmcp.ini: use " + dedicated + " (it asks the user)", true);
            return RunRow(ctx, row, prms, "gpig_call:" + method, true);
        }

        // ---- gpig_status ----

        JValue RunStatus(CallContext ctx)
        {
            JValue o = JValue.NewObject();
            o.Set("bridge", BridgeStatus != null ? BridgeStatus() : JValue.NewObject());
            o.Set("pipe", pipe.StatusJson());
            o.Set("tools", catalog.StatusJson());
            if (pipe.Ready)
            {
                PendingCall pc = pipe.Begin("status", JValue.NewObject(), StatusTimeout());
                ctx.Track(pc);
                PipeResult r = pc.Wait();
                string et = ErrorText(r);
                if (et != null) o.Set("game", et);
                else o.Set("game", r.Result);
                ctx.Outcome = et == null ? "ok" : "game-error";
            }
            else
            {
                o.Set("game", NotConnectedText());
                ctx.Outcome = "offline";
            }
            return TextResult(JsonWriter.WriteTopLines(o), false);
        }

        int StatusTimeout()
        {
            ToolDef row = catalog.FindMethod("status");
            return (row != null ? row.TimeoutMs : 2000) + 1500;
        }

        int TimeoutOf(string method, int def)
        {
            ToolDef row = catalog.FindMethod(method);
            return (row != null ? row.TimeoutMs : def) + 1500;
        }

        // ---- events ----

        // Applies the session cursor rules to one events.poll result; returns the kept events.
        static List<JValue> FilterEvents(JValue res, long since, out long maxSeq)
        {
            List<JValue> kept = new List<JValue>();
            maxSeq = since;
            JValue evs = res != null ? res.Get("events") : null;
            if (evs == null || !evs.IsArray) return kept;
            foreach (JValue e in evs.Items)
            {
                long seq = e.IsObject && e.Get("seq") != null ? e.Get("seq").AsLong(-1) : -1;
                if (seq >= 0 && seq <= since) continue;   // "since" means: last seq already seen
                kept.Add(e);
                if (seq > maxSeq) maxSeq = seq;
            }
            return kept;
        }

        JValue RunEvents(CallContext ctx, JValue args)
        {
            string verr = SchemaCheck.Validate(catalog.Find(ToolCatalog.CuratedEvents).Schema, args);
            if (verr != null) return TextResult("INVALID_ARGUMENTS for gpig_events_poll:\n" + verr, true);
            if (!pipe.Ready) { ctx.Outcome = "offline"; return TextResult(NotConnectedText(), true); }
            NotifyTool(ctx, "gpig_events_poll");
            Session s = ctx.Sess;
            bool useCursor = args.Get("since") == null;
            long since = useCursor ? s.CursorFor(pipe.ServerNonce) : args.Get("since").AsLong(0);
            if (since < 0) since = 0;
            int max = (int)(args.Get("max") != null ? args.Get("max").AsLong(100) : 100);
            int waitMs = (int)(args.Get("wait_ms") != null ? args.Get("wait_ms").AsLong(0) : 0);
            DateTime until = DateTime.UtcNow.AddMilliseconds(waitMs);
            int timeout = TimeoutOf("events.poll", 2000);
            while (true)
            {
                JValue p = JValue.NewObject().Set("since", since).Set("max", max);
                JValue kinds = args.Get("kinds");
                if (kinds != null) p.Set("kinds", kinds.Clone());
                PendingCall pc = pipe.Begin("events.poll", p, timeout);
                ctx.Track(pc);
                PipeResult r = pc.Wait();
                string et = ErrorText(r);
                if (et != null) { ctx.Outcome = "error"; return TextResult(et, true); }
                long head = r.Result.Get("head") != null ? r.Result.Get("head").AsLong(-1) : -1;
                if (head >= 0 && head < since)
                {
                    // ring restarted (game restart): start over from 0
                    since = 0;
                    if (useCursor) s.SetCursor(pipe.ServerNonce, 0);
                    continue;
                }
                long maxSeq;
                List<JValue> kept = FilterEvents(r.Result, since, out maxSeq);
                if (kept.Count > 0 || DateTime.UtcNow >= until || ctx.Cancelled || !pipe.Ready)
                {
                    if (useCursor) s.SetCursor(pipe.ServerNonce, maxSeq);
                    JValue outv = JValue.NewObject();
                    outv.Set("since", since);
                    outv.Set("cursor", maxSeq);
                    if (r.Result.Get("head") != null) outv.Set("head", r.Result.Get("head").Clone());
                    if (r.Result.Get("dropped") != null) outv.Set("dropped", r.Result.Get("dropped").Clone());
                    JValue arr = JValue.NewArray();
                    foreach (JValue e in kept) arr.Add(e);
                    outv.Set("events", arr);
                    ctx.Outcome = "ok " + kept.Count + " events";
                    return TextResult(Cap(JsonWriter.WriteTopLines(outv), 1000000), false);
                }
                Thread.Sleep(100);
            }
        }

        // ---- gpig_observe ----

        JValue RunObserve(CallContext ctx, JValue args)
        {
            string verr = SchemaCheck.Validate(catalog.Find(ToolCatalog.CuratedObserve).Schema, args);
            if (verr != null) return TextResult("INVALID_ARGUMENTS for gpig_observe:\n" + verr, true);
            if (!pipe.Ready) { ctx.Outcome = "offline"; return TextResult(NotConnectedText(), true); }
            NotifyTool(ctx, "gpig_observe");
            Session s = ctx.Sess;
            bool wantImage = args.Get("image") == null || args.Get("image").AsBool(true);
            int width = (int)(args.Get("width") != null ? args.Get("width").AsLong(cfg.MaxImageWidth) : cfg.MaxImageWidth);
            if (width > cfg.ImageWidthCap) width = cfg.ImageWidthCap;
            string fmt = args.Get("format") != null ? (args.Get("format").AsString(cfg.ImageFormat) == "png" ? "png" : "jpeg") : cfg.ImageFormat;
            int quality = (int)(args.Get("quality") != null ? args.Get("quality").AsLong(cfg.ImageQuality) : cfg.ImageQuality);
            int evMax = (int)(args.Get("events_max") != null ? args.Get("events_max").AsLong(50) : 50);

            long cursor = s.CursorFor(pipe.ServerNonce);
            bool first = cursor < 0;
            long since = first ? 0 : cursor;

            PendingCall pState = pipe.Begin("state.get", JValue.NewObject(), TimeoutOf("state.get", 1000));
            ctx.Track(pState);
            PendingCall pLock = pipe.Begin("focus.get", JValue.NewObject(), TimeoutOf("focus.get", 1000));
            ctx.Track(pLock);
            PendingCall pEv = pipe.Begin("events.poll", JValue.NewObject().Set("since", since).Set("max", first ? 500 : Math.Max(1, evMax)),
                                         TimeoutOf("events.poll", 1000));
            ctx.Track(pEv);
            PendingCall pCap = null;
            string capSkip = null;
            if (wantImage)
            {
                int ms;
                if (!guard.CaptureBucket.Take(out ms)) capSkip = "skipped: bridge rate limit (frame.capture 2/s), retry in " + ms + " ms";
                else
                {
                    pCap = pipe.Begin("frame.capture", JValue.NewObject().Set("width", width).Set("overlay", false), TimeoutOf("frame.capture", 2500));
                    ctx.Track(pCap);
                }
            }

            StringBuilder sb = new StringBuilder();
            sb.Append("GPigMAN observe ").Append(DateTime.Now.ToString("HH:mm:ss", CultureInfo.InvariantCulture));
            JValue gv = pipe.Hello != null ? pipe.Hello.Get("gpigVersion") : null;
            sb.Append(" (game ").Append(gv != null ? gv.AsString("?") : "?").Append(", pid ").Append(pipe.GamePid).Append(")\n");

            PipeResult rs = pState.Wait();
            string e1 = ErrorText(rs);
            sb.Append("state: ").Append(e1 ?? Cap(rs.Result.ToJson(), 60000)).Append('\n');
            PipeResult rl = pLock.Wait();
            string e2 = ErrorText(rl);
            sb.Append("focus: ").Append(e2 ?? Cap(rl.Result.ToJson(), 8000)).Append('\n');

            PipeResult re = pEv.Wait();
            string e3 = ErrorText(re);
            if (e3 != null) sb.Append("events: ").Append(e3).Append('\n');
            else
            {
                long head = re.Result.Get("head") != null ? re.Result.Get("head").AsLong(-1) : -1;
                if (head >= 0 && head < since) { since = 0; first = true; }   // ring restarted; report what we have
                long maxSeq;
                List<JValue> kept = FilterEvents(re.Result, since, out maxSeq);
                int skipped = 0;
                if (first && kept.Count > evMax) { skipped = kept.Count - evMax; kept = kept.GetRange(kept.Count - evMax, evMax); }
                s.SetCursor(pipe.ServerNonce, maxSeq);
                JValue dropped = re.Result.Get("dropped");
                sb.Append("events: ").Append(kept.Count).Append(" new (since ").Append(since).Append(", cursor now ").Append(maxSeq);
                if (dropped != null) sb.Append(", dropped ").Append(dropped.ToJson());
                if (skipped > 0) sb.Append(", ").Append(skipped).Append(" older ones not listed");
                sb.Append(")\n");
                foreach (JValue e in kept) sb.Append("  ").Append(Cap(e.ToJson(), 2000)).Append('\n');
            }

            JValue content = JValue.NewArray();
            if (pCap != null)
            {
                PipeResult rc = pCap.Wait();
                string e4 = ErrorText(rc);
                if (e4 != null) sb.Append("image: unavailable: ").Append(e4).Append('\n');
                else if (rc.Bin == null || rc.Bin.Length == 0) sb.Append("image: the game returned no pixels\n");
                else
                {
                    JValue img;
                    string meta;
                    string ie = EncodeFrame(rc.Result, rc.Bin, fmt, quality, out img, out meta);
                    if (ie != null) sb.Append("image: encode failed: ").Append(ie).Append('\n');
                    else
                    {
                        content.Add(img);
                        JValue enc = img;
                        sb.Append("image: ").Append(Cap(StripBin(rc.Result).ToJson(), 2000)).Append(" encoded ")
                          .Append(fmt).Append(' ').Append(enc.Get("data").Text.Length * 3 / 4 / 1024).Append(" KB\n");
                    }
                }
            }
            else if (capSkip != null) sb.Append("image: ").Append(capSkip).Append('\n');

            content.Add(JValue.NewObject().Set("type", "text").Set("text", sb.ToString()));
            bool allFailed = e1 != null && e2 != null && e3 != null;
            ctx.Outcome = allFailed ? "error" : "ok";
            return JValue.NewObject().Set("content", content).Set("isError", allFailed);
        }

        static JValue StripBin(JValue r)
        {
            JValue c = r.Clone();
            c.Remove("bin");
            return c;
        }
    }
}
