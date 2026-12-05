// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: MCP "Streamable HTTP" server, legacy era only (protocol 2025-11-25 and 2025-06-18), with sessions.
//
// Request check order (each failure ends the request):
//   remote IP (at accept) -> Host exact -> Origin / Sec-Fetch-* = 403 -> path /mcp -> method (GET/other 405)
//   -> bearer token (401, lockout) -> Content-Type application/json (415) -> JSON (400 empty; arrays 400)
//   -> notifications / client responses = 202 -> initialize -> MCP-Protocol-Version (unsupported = 400 EMPTY body)
//   -> Mcp-Session-Id (missing 400 empty, unknown 404 empty) -> dispatch.
// The 400-with-empty-body answers are what makes a 2026-07-28 ("modern") client fall back to initialize: the spec says
// "If the body is empty or is not a recognized modern JSON-RPC error, fall back to initialize". A session-less request
// is never answered with -32601 / -32020 / -32022.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

namespace GpigMcp
{
    public sealed class Session
    {
        public string Id = "";
        public string Prefix = "";
        public DateTime CreatedUtc, LastUsedUtc, LastToolUtc;
        public string Protocol = "";
        public string ClientName = "", ClientVersion = "";
        public string Remote = "";
        public string LastTool = "";
        public bool Initialized;
        public readonly TokenBucket Calls = new TokenBucket(20, 40);
        public readonly Dictionary<string, CallContext> Active = new Dictionary<string, CallContext>(StringComparer.Ordinal);
        long cursor = -1;
        string cursorNonce = "";
        readonly object sync = new object();

        public void Touch() { lock (sync) LastUsedUtc = DateTime.UtcNow; }

        public void MarkTool(string tool)
        {
            lock (sync) { LastTool = tool; LastToolUtc = DateTime.UtcNow; }
        }

        public long CursorFor(string nonce)
        {
            lock (sync) return nonce == cursorNonce ? cursor : -1;
        }

        public void SetCursor(string nonce, long v)
        {
            lock (sync) { cursorNonce = nonce; cursor = v; }
        }

        // rpc.client notification params (drives the overlay indicator and the Settings [MCP] status).
        public JValue ClientNotice(string state, string tool, Config cfg)
        {
            JValue p = JValue.NewObject();
            p.Set("state", state);
            p.Set("client", JValue.NewObject().Set("name", ClientName).Set("version", ClientVersion));
            p.Set("remote", Remote);
            if (tool != null) p.Set("tool", tool);
            p.Set("bridge", McpServer.BridgeNotice(cfg));
            return p;
        }
    }

    public sealed class McpServer : IHttpHandler
    {
        public static readonly string[] Versions = { "2025-11-25", "2025-06-18" };
        public const int MaxSessions = 4;
        static readonly TimeSpan IdleExpiry = TimeSpan.FromHours(24);

        readonly Config cfg;
        readonly Guard guard;
        readonly PipeClient pipe;
        readonly ToolCatalog catalog;
        readonly ToolRunner runner;
        readonly object sessLock = new object();
        readonly Dictionary<string, Session> sessions = new Dictionary<string, Session>(StringComparer.Ordinal);
        readonly DateTime startedUtc = DateTime.UtcNow;
        public HttpServer Http;
        public string TokenHashPrefix = "";
        long requests;
        Thread ticker;
        volatile bool stopping;
        bool announcedClosed = true;

        public McpServer(Config c, Guard g, PipeClient p, ToolCatalog cat)
        {
            cfg = c; guard = g; pipe = p; catalog = cat;
            runner = new ToolRunner(c, p, cat, g);
            runner.BridgeStatus = BridgeStatus;
            pipe.OnReady = PushClientState;
        }

        public static JValue BridgeNotice(Config cfg)
        {
            return JValue.NewObject()
                .Set("version", Program.Version)
                .Set("bind", cfg.Bind + ":" + cfg.Port.ToString(CultureInfo.InvariantCulture))
                .Set("allowRemote", cfg.AllowRemoteText())
                .Set("image", cfg.ImageFormat + " q" + cfg.ImageQuality + " " + cfg.MaxImageWidth + "px")
                .Set("promptOnActions", cfg.PromptOnActions)
                .Set("tokenFile", cfg.TokenFile);
        }

        public void Start()
        {
            ticker = new Thread(Tick);
            ticker.IsBackground = true;
            ticker.Name = "mcp-ticker";
            ticker.Start();
        }

        public void Stop()
        {
            stopping = true;
            if (pipe.Ready) pipe.Notify("rpc.client", ClosedNotice());
        }

        JValue ClosedNotice()
        {
            Session tmp = new Session();
            return tmp.ClientNotice("closed", null, cfg);
        }

        // ---- periodic: session expiry + rpc.client keep-alive every 10 s ----

        void Tick()
        {
            int n = 0;
            while (!stopping)
            {
                Thread.Sleep(1000);
                n++;
                List<Session> expired = new List<Session>();
                lock (sessLock)
                {
                    foreach (Session s in sessions.Values)
                        if (DateTime.UtcNow - s.LastUsedUtc > IdleExpiry) expired.Add(s);
                    foreach (Session s in expired) sessions.Remove(s.Id);
                }
                foreach (Session s in expired) Log.Line("[mcp] session " + s.Prefix + " expired (idle 24 h)");
                if (expired.Count > 0) PushClientState();
                if (n % 10 == 0) PushClientState();
            }
        }

        void PushClientState()
        {
            Session newest = null;
            int count;
            lock (sessLock)
            {
                count = sessions.Count;
                foreach (Session s in sessions.Values)
                    if (newest == null || s.LastUsedUtc > newest.LastUsedUtc) newest = s;
            }
            if (!pipe.Ready) return;
            if (newest == null)
            {
                if (!announcedClosed) { pipe.Notify("rpc.client", ClosedNotice()); announcedClosed = true; }
                return;
            }
            announcedClosed = false;
            string state = (DateTime.UtcNow - newest.LastUsedUtc).TotalSeconds > 60 ? "idle" : "session";
            pipe.Notify("rpc.client", newest.ClientNotice(state, null, cfg));
        }

        JValue BridgeStatus()
        {
            JValue o = JValue.NewObject();
            o.Set("version", Program.Version);
            o.Set("pid", Process.GetCurrentProcess().Id);
            o.Set("uptimeS", (long)(DateTime.UtcNow - startedUtc).TotalSeconds);
            o.Set("endpoint", "http://" + cfg.Bind + ":" + cfg.Port + "/mcp");
            o.Set("allowRemote", cfg.AllowRemoteText());
            o.Set("protocols", JValue.NewArray().Add(Versions[0]).Add(Versions[1]));
            o.Set("connections", Http != null ? Http.OpenConnections : 0);
            o.Set("requests", Interlocked.Read(ref requests));
            o.Set("tokenSha256Prefix", TokenHashPrefix);
            o.Set("promptOnActions", cfg.PromptOnActions);
            JValue arr = JValue.NewArray();
            lock (sessLock)
            {
                foreach (Session s in sessions.Values)
                    arr.Add(JValue.NewObject()
                        .Set("id", s.Prefix)
                        .Set("client", s.ClientName + " " + s.ClientVersion)
                        .Set("remote", s.Remote)
                        .Set("protocol", s.Protocol)
                        .Set("idleS", (long)(DateTime.UtcNow - s.LastUsedUtc).TotalSeconds)
                        .Set("lastTool", s.LastTool));
            }
            o.Set("sessions", arr);
            return o;
        }

        // ---- HTTP layer ----

        public HttpResponse OnHeaders(HttpRequest r)
        {
            Interlocked.Increment(ref requests);
            if (!guard.HostAllowed(r.Header("Host")))
            {
                Log.Limited("host:" + r.RemoteText, 60, "[http] " + r.RemoteText + " 403: Host '" + Log.Sanitize(r.Header("Host"), 80) + "' is not " + cfg.Bind + ":" + cfg.Port);
                return HttpResponse.Empty(403);
            }
            if (r.Header("Origin") != null)
            {
                Log.Limited("origin:" + r.RemoteText, 60, "[http] " + r.RemoteText + " 403: Origin header present ('" + Log.Sanitize(r.Header("Origin"), 80) + "'): browsers are not accepted");
                return HttpResponse.Empty(403);
            }
            // Fetch Metadata (review 2026-11-10): browsers that send it always send Sec-Fetch-Site, so Site / Dest / User are
            // refused. A lone "Sec-Fetch-Mode: cors" is tolerated: Node's built-in fetch (undici) sends it on every request
            // (VERIFIED with node v24), and Node-based MCP clients must work. Any other Sec-Fetch-Mode value is refused.
            foreach (KeyValuePair<string, string> h in r.HeaderList)
            {
                bool refuse = false;
                if (h.Key.StartsWith("Sec-Fetch-", StringComparison.OrdinalIgnoreCase))
                {
                    if (string.Equals(h.Key, "Sec-Fetch-Mode", StringComparison.OrdinalIgnoreCase))
                        refuse = !string.Equals(h.Value.Trim(), "cors", StringComparison.OrdinalIgnoreCase);
                    else refuse = true;
                }
                if (refuse)
                {
                    Log.Limited("secfetch:" + r.RemoteText, 60, "[http] " + r.RemoteText + " 403: " + Log.Sanitize(h.Key, 40) + " header present: browsers are not accepted");
                    return HttpResponse.Empty(403);
                }
            }
            if (r.Path != "/mcp")
            {
                Log.Limited("path:" + r.RemoteText, 60, "[http] " + r.RemoteText + " 404 " + r.Method + " " + Log.Sanitize(r.Path, 80));
                return HttpResponse.Empty(404);
            }
            if (r.Method != "POST" && r.Method != "DELETE")
                return HttpResponse.Empty(405).With("Allow", "POST, DELETE");
            if (!guard.CheckAuth(r.Header("Authorization"), r.RemoteText))
                return HttpResponse.Empty(401).With("WWW-Authenticate", "Bearer realm=\"gpigman\"");
            if (r.Method == "DELETE")
            {
                string sid = r.Header("Mcp-Session-Id");
                if (sid == null) return HttpResponse.Empty(400);
                Session s;
                lock (sessLock)
                {
                    if (sessions.TryGetValue(sid, out s)) sessions.Remove(sid);
                }
                if (s == null) return HttpResponse.Empty(404);
                Log.Line("[mcp] " + r.RemoteText + " session " + s.Prefix + " ended by the client (DELETE)");
                PushClientState();
                return HttpResponse.Empty(204);
            }
            string ct = r.Header("Content-Type");
            if (ct == null || !ct.Trim().StartsWith("application/json", StringComparison.OrdinalIgnoreCase))
                return HttpResponse.Empty(415);
            return null;
        }

        public HttpResponse OnRequest(HttpRequest r)
        {
            Stopwatch sw = Stopwatch.StartNew();
            JValue msg;
            try { msg = JsonParser.ParseUtf8(r.Body, 0, r.Body.Length, JsonParser.DefaultMaxDepth); }
            catch (JsonException e)
            {
                Log.Line("[mcp] " + r.RemoteText + " 400: body is not valid JSON (" + e.Message + ")");
                return HttpResponse.Empty(400);
            }
            if (!msg.IsObject)
            {
                Log.Line("[mcp] " + r.RemoteText + " 400: body is " + (msg.IsArray ? "a JSON array (batching is not supported)" : "not a JSON object"));
                return HttpResponse.Empty(400);
            }
            JValue mv = msg.Get("method");
            bool hasId = msg.Has("id");
            if (mv == null)
            {
                if (hasId && (msg.Has("result") || msg.Has("error"))) return HttpResponse.Empty(202);  // we never send requests
                return HttpResponse.Empty(400);
            }
            if (!mv.IsString) return HttpResponse.Empty(400);
            string method = mv.Text;
            JValue prms = msg.Get("params");
            if (!hasId) return Notification(r, method, prms);

            JValue idv = msg.Get("id");
            if (!(idv.IsString || (idv.IsNumber && idv.IsIntegral)))
                return HttpResponse.Json(400, ErrorJson(JValue.Null(), -32600, "id must be a string or an integer", null));
            JValue jr = msg.Get("jsonrpc");
            if (jr == null || jr.AsString("") != "2.0")
                return HttpResponse.Json(400, ErrorJson(idv, -32600, "jsonrpc must be \"2.0\"", null));
            bool badParams = prms != null && !prms.IsObject && !prms.IsNull;
            if (prms == null || prms.IsNull || badParams) prms = JValue.NewObject();

            if (method == "initialize")
            {
                if (badParams) return HttpResponse.Json(200, ErrorJson(idv, -32602, "params must be an object", null));
                return Initialize(r, idv, prms, sw);
            }

            string pv = r.Header("MCP-Protocol-Version");
            if (pv != null && !Supported(pv))
            {
                Log.Limited("pv:" + pv, 60, "[mcp] " + r.RemoteText + " 400 (empty): MCP-Protocol-Version " + Log.Sanitize(pv, 40)
                            + " not supported (" + Log.Sanitize(method, 40) + "); a modern client falls back to initialize");
                return HttpResponse.Empty(400);
            }
            string sid = r.Header("Mcp-Session-Id");
            if (sid == null)
            {
                Log.Limited("nosid:" + method, 60, "[mcp] " + r.RemoteText + " 400 (empty): " + Log.Sanitize(method, 40) + " without Mcp-Session-Id");
                return HttpResponse.Empty(400);
            }
            Session s = FindSession(sid);
            if (s == null)
            {
                Log.Limited("badsid", 30, "[mcp] " + r.RemoteText + " 404: unknown or expired session (client must initialize again)");
                return HttpResponse.Empty(404);
            }
            s.Touch();
            if (badParams) return HttpResponse.Json(200, ErrorJson(idv, -32602, "params must be an object", null));

            string tool = "";
            CallContext ctx = null;
            string body;
            try
            {
                switch (method)
                {
                    case "ping":
                        body = ResultJson(idv, JValue.NewObject());
                        break;
                    case "tools/list":
                        body = ResultJson(idv, catalog.ToolsListJson());
                        break;
                    case "tools/call":
                        {
                            JValue nv = prms.Get("name");
                            if (nv == null || !nv.IsString) { body = ErrorJson(idv, -32602, "tools/call needs params.name", null); break; }
                            tool = nv.Text;
                            ToolDef t = catalog.Find(tool);
                            if (t == null)
                            {
                                body = ErrorJson(idv, -32602, "Unknown tool: " + Log.Sanitize(tool, 64), null);
                                break;
                            }
                            JValue args = prms.Get("arguments");
                            if (args == null || args.IsNull) args = JValue.NewObject();
                            if (!args.IsObject) { body = ErrorJson(idv, -32602, "tools/call arguments must be an object", null); break; }
                            int retry;
                            if (!s.Calls.Take(out retry))
                            {
                                body = ResultJson(idv, ToolRunner.TextResult("BUSY (bridge rate limit, 20 calls/s per session): retry in " + retry + " ms", true));
                                break;
                            }
                            ctx = new CallContext();
                            ctx.Sess = s;
                            ctx.RequestKey = idv.ToJson();
                            lock (s.Active) s.Active[ctx.RequestKey] = ctx;
                            JValue result;
                            try { result = runner.Call(ctx, t, args); }
                            finally { lock (s.Active) s.Active.Remove(ctx.RequestKey); }
                            body = ResultJson(idv, result);
                            if (body.Length > HttpServer.MaxResponseBytes)
                            {
                                body = ResultJson(idv, ToolRunner.TextResult("RESULT_TOO_LARGE: " + body.Length
                                    + " bytes (bridge cap 12 MiB); ask for less (smaller width, max, offset, sections)", true));
                                ctx.Outcome += " (too large)";
                            }
                            break;
                        }
                    default:
                        body = ErrorJson(idv, -32601, "Method not found: " + Log.Sanitize(method, 64), null);
                        break;
                }
            }
            catch (Exception e)
            {
                Log.Line("[mcp] internal error in " + method + ": " + e.GetType().Name + ": " + e.Message);
                body = ErrorJson(idv, -32603, "bridge internal error: " + e.GetType().Name, null);
            }
            string line = "[mcp] " + r.RemoteText + " s=" + s.Prefix + " " + method;
            if (tool.Length > 0) line += " " + Log.Sanitize(tool, 64);
            if (ctx != null) line += " -> " + ctx.Outcome + " args=" + ctx.LogArgs;
            line += " (" + sw.ElapsedMilliseconds + " ms)";
            Log.Line(line);
            return HttpResponse.Json(200, body);
        }

        static bool Supported(string v)
        {
            foreach (string s in Versions) if (s == v) return true;
            return false;
        }

        Session FindSession(string sid)
        {
            lock (sessLock)
            {
                Session s;
                if (!sessions.TryGetValue(sid, out s)) return null;
                if (DateTime.UtcNow - s.LastUsedUtc > IdleExpiry) { sessions.Remove(sid); return null; }
                return s;
            }
        }

        HttpResponse Notification(HttpRequest r, string method, JValue prms)
        {
            string pv = r.Header("MCP-Protocol-Version");
            if (pv != null && !Supported(pv)) return HttpResponse.Empty(400);
            string sid = r.Header("Mcp-Session-Id");
            Session s = sid != null ? FindSession(sid) : null;
            if (sid != null && s == null) return HttpResponse.Empty(404);
            if (s == null)
            {
                Log.Limited("notif-nosid", 60, "[mcp] " + r.RemoteText + " notification " + Log.Sanitize(method, 40) + " without a session: ignored");
                return HttpResponse.Empty(202);
            }
            s.Touch();
            if (method == "notifications/initialized")
            {
                s.Initialized = true;
            }
            else if (method == "notifications/cancelled" && prms != null && prms.IsObject)
            {
                JValue rid = prms.Get("requestId");
                if (rid != null)
                {
                    CallContext ctx;
                    lock (s.Active) s.Active.TryGetValue(rid.ToJson(), out ctx);
                    if (ctx != null)
                    {
                        ctx.Cancelled = true;
                        List<int> ids;
                        lock (ctx.PipeIds) ids = new List<int>(ctx.PipeIds);
                        foreach (int id in ids) pipe.Notify("rpc.cancel", JValue.NewObject().Set("id", id));
                        Log.Line("[mcp] " + r.RemoteText + " s=" + s.Prefix + " cancelled request " + Log.Sanitize(rid.ToJson(), 40)
                                 + " (rpc.cancel sent for " + ids.Count + " pipe call(s))");
                    }
                }
            }
            return HttpResponse.Empty(202);
        }

        HttpResponse Initialize(HttpRequest r, JValue idv, JValue prms, Stopwatch sw)
        {
            JValue pvv = prms.Get("protocolVersion");
            if (pvv == null || !pvv.IsString)
                return HttpResponse.Json(200, ErrorJson(idv, -32602, "initialize needs params.protocolVersion", null));
            string negotiated = Supported(pvv.Text) ? pvv.Text : Versions[0];
            Session s = new Session();
            s.Id = NewSessionId();
            s.Prefix = s.Id.Substring(0, 8);
            s.CreatedUtc = s.LastUsedUtc = DateTime.UtcNow;
            s.Protocol = negotiated;
            s.Remote = r.RemoteText;
            JValue ci = prms.Get("clientInfo");
            if (ci != null && ci.IsObject)
            {
                s.ClientName = Log.Sanitize(ci.Get("name") != null ? ci.Get("name").AsString("") : "", 64);
                s.ClientVersion = Log.Sanitize(ci.Get("version") != null ? ci.Get("version").AsString("") : "", 32);
            }
            Session evicted = null;
            lock (sessLock)
            {
                if (sessions.Count >= MaxSessions)
                {
                    foreach (Session o in sessions.Values)
                        if (evicted == null || o.LastUsedUtc < evicted.LastUsedUtc) evicted = o;
                    if (evicted != null) sessions.Remove(evicted.Id);
                }
                sessions[s.Id] = s;
            }
            if (evicted != null) Log.Line("[mcp] session " + evicted.Prefix + " evicted (more than " + MaxSessions + " sessions)");

            string gv = catalog.GpigVersion;
            JValue result = JValue.NewObject()
                .Set("protocolVersion", negotiated)
                .Set("capabilities", JValue.NewObject().Set("tools", JValue.NewObject().Set("listChanged", false)))
                .Set("serverInfo", JValue.NewObject()
                    .Set("name", "gpigman")
                    .Set("title", "GPigMAN (G-Force)")
                    .Set("version", Program.Version + "/" + (pipe.Ready && gv.Length > 0 ? gv : "game offline")))
                .Set("instructions", ToolCatalog.Instructions);
            Log.Line("[mcp] " + r.RemoteText + " session " + s.Prefix + " initialized: client '" + s.ClientName + "' " + s.ClientVersion
                     + ", asked " + Log.Sanitize(pvv.Text, 32) + ", using " + negotiated + " (" + sw.ElapsedMilliseconds + " ms)");
            PushClientState();
            return HttpResponse.Json(200, ResultJson(idv, result)).With("Mcp-Session-Id", s.Id);
        }

        static string NewSessionId()
        {
            byte[] b = new byte[32];
            using (RNGCryptoServiceProvider rng = new RNGCryptoServiceProvider()) rng.GetBytes(b);
            return Convert.ToBase64String(b).TrimEnd('=').Replace('+', '-').Replace('/', '_');
        }

        static string ResultJson(JValue id, JValue result)
        {
            return JValue.NewObject().Set("jsonrpc", "2.0").Set("id", id).Set("result", result).ToJson();
        }

        static string ErrorJson(JValue id, int code, string message, JValue data)
        {
            JValue err = JValue.NewObject().Set("code", code).Set("message", message);
            if (data != null) err.Set("data", data);
            return JValue.NewObject().Set("jsonrpc", "2.0").Set("id", id).Set("error", err).ToJson();
        }
    }
}
