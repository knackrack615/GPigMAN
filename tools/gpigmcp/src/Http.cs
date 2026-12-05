// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: minimal HTTP/1.1 server on TcpListener (no HttpListener, no http.sys URL ACL).
// - Binds one IPv4 address; a remote outside AllowRemote is reset (linger 0) before a byte is read.
// - Request line + headers <= 16 KiB / 64 headers, 10 s header deadline, 60 s keep-alive idle.
// - Body by Content-Length or chunked, <= 1 MiB (413). Both framings at once = 400 (smuggling guard).
// - Responses always carry Content-Length (never chunked); no CORS headers, ever.
// - At most 8 open connections. At the cap the oldest connection that never passed auth is closed, else the oldest
//   idle one, else the new one (review 2026-11-10: pre-auth sockets could hold every slot).
// - Every 4xx response closes the connection; the first request on a connection has the 10 s header deadline.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;

namespace GpigMcp
{
    public sealed class HttpRequest
    {
        public string Method = "";
        public string Target = "";
        public string Path = "";
        public string Version = "";
        public readonly List<KeyValuePair<string, string>> HeaderList = new List<KeyValuePair<string, string>>();
        public readonly Dictionary<string, string> Headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public byte[] Body = new byte[0];
        public IPAddress Remote;
        public string RemoteText = "";
        public bool HasBody;            // Content-Length > 0 or chunked
        public bool KeepAlive = true;

        public string Header(string name)
        {
            string v;
            return Headers.TryGetValue(name, out v) ? v : null;
        }
    }

    public sealed class HttpResponse
    {
        public int Status;
        public byte[] Body;
        public string ContentType;
        public bool Close;
        public readonly List<KeyValuePair<string, string>> Extra = new List<KeyValuePair<string, string>>();

        public HttpResponse(int status) { Status = status; }

        public static HttpResponse Empty(int status) { return new HttpResponse(status); }

        public static HttpResponse Json(int status, string json)
        {
            HttpResponse r = new HttpResponse(status);
            r.Body = Encoding.UTF8.GetBytes(json);
            r.ContentType = "application/json";
            return r;
        }

        public HttpResponse With(string name, string value)
        {
            Extra.Add(new KeyValuePair<string, string>(name, value));
            return this;
        }

        public static string Reason(int code)
        {
            switch (code)
            {
                case 100: return "Continue";
                case 200: return "OK";
                case 202: return "Accepted";
                case 204: return "No Content";
                case 400: return "Bad Request";
                case 401: return "Unauthorized";
                case 403: return "Forbidden";
                case 404: return "Not Found";
                case 405: return "Method Not Allowed";
                case 408: return "Request Timeout";
                case 411: return "Length Required";
                case 413: return "Content Too Large";
                case 415: return "Unsupported Media Type";
                case 429: return "Too Many Requests";
                case 431: return "Request Header Fields Too Large";
                case 500: return "Internal Server Error";
                case 501: return "Not Implemented";
                case 503: return "Service Unavailable";
                case 505: return "HTTP Version Not Supported";
                default: return "Status";
            }
        }
    }

    // One accepted connection (slot accounting for the connection cap).
    public sealed class ConnSlot
    {
        public Socket S;
        public long Seq;
        public volatile bool Authed;   // a request on it passed every header check incl. the bearer token
        public volatile bool Busy;     // a request is being read / handled / answered
    }

    public interface IHttpHandler
    {
        // Header-only checks (Host, Origin, path, method, auth, content type). null = continue and read the body.
        HttpResponse OnHeaders(HttpRequest r);
        // Full request (body read).
        HttpResponse OnRequest(HttpRequest r);
    }

    public sealed class HttpServer
    {
        public const int MaxHeaderBytes = 16 * 1024;
        public const int MaxHeaders = 64;
        public const int MaxBody = 1024 * 1024;
        public const int MaxConnections = 8;
        public const int HeaderTimeoutMs = 10000;
        public const int IdleTimeoutMs = 60000;
        public const int MaxResponseBytes = 12 * 1024 * 1024;

        readonly Config cfg;
        readonly Guard guard;
        readonly IHttpHandler handler;
        TcpListener listener;
        Thread acceptThread;
        volatile bool stopping;
        readonly object connSync = new object();
        readonly List<ConnSlot> conns = new List<ConnSlot>();
        long connSeq;

        public HttpServer(Config c, Guard g, IHttpHandler h) { cfg = c; guard = g; handler = h; }

        public int OpenConnections { get { lock (connSync) return conns.Count; } }

        public void Start()
        {
            listener = new TcpListener(cfg.BindAddr, cfg.Port);
            listener.ExclusiveAddressUse = true;
            listener.Start(16);
            acceptThread = new Thread(AcceptLoop);
            acceptThread.IsBackground = true;
            acceptThread.Name = "http-accept";
            acceptThread.Start();
            Log.Line("[http] listening on http://" + cfg.Bind + ":" + cfg.Port + "/mcp, accepting only " + cfg.AllowRemoteText());
        }

        public void Stop()
        {
            stopping = true;
            try { if (listener != null) listener.Stop(); } catch (Exception) { }
            lock (connSync)
            {
                foreach (ConnSlot c in conns) { try { c.S.Close(); } catch (Exception) { } }
                conns.Clear();
            }
        }

        void AcceptLoop()
        {
            while (!stopping)
            {
                Socket s;
                try { s = listener.AcceptSocket(); }
                catch (Exception e)
                {
                    if (stopping) return;
                    Log.Limited("accept", 10, "[http] accept failed: " + e.Message);
                    Thread.Sleep(200);
                    continue;
                }
                IPEndPoint ep = s.RemoteEndPoint as IPEndPoint;
                IPAddress ra = ep != null ? ep.Address : null;
                if (ra != null && ra.IsIPv4MappedToIPv6) ra = ra.MapToIPv4();
                if (!guard.RemoteAllowed(ra))
                {
                    string rs = ra != null ? ra.ToString() : "?";
                    Log.Limited("remote:" + rs, 60, "[http] connection from " + rs + " refused (not in AllowRemote)");
                    Abort(s);
                    continue;
                }
                ConnSlot slot = new ConnSlot();
                slot.S = s;
                bool refused = false;
                lock (connSync)
                {
                    if (conns.Count >= MaxConnections)
                    {
                        ConnSlot victim = null;
                        foreach (ConnSlot c in conns) if (!c.Authed && (victim == null || c.Seq < victim.Seq)) victim = c;
                        if (victim == null) foreach (ConnSlot c in conns) if (!c.Busy && (victim == null || c.Seq < victim.Seq)) victim = c;
                        if (victim != null)
                        {
                            Log.Limited("maxconn", 10, "[http] " + MaxConnections + " connections open: closing the oldest " + (victim.Authed ? "idle" : "unauthenticated") + " one");
                            conns.Remove(victim);
                            Abort(victim.S);
                        }
                        else
                        {
                            Log.Limited("maxconn", 10, "[http] " + MaxConnections + " busy authenticated connections: dropping the new one");
                            refused = true;
                        }
                    }
                    if (!refused)
                    {
                        slot.Seq = ++connSeq;
                        conns.Add(slot);
                    }
                }
                if (refused) { Abort(s); continue; }
                Thread t = new Thread(ConnMain);
                t.IsBackground = true;
                t.Name = "http-conn";
                t.Start(slot);
            }
        }

        static void Abort(Socket s)
        {
            try { s.LingerState = new LingerOption(true, 0); } catch (Exception) { }
            try { s.Close(); } catch (Exception) { }
        }

        void ConnMain(object o)
        {
            ConnSlot slot = (ConnSlot)o;
            Socket s = slot.S;
            try
            {
                s.NoDelay = true;
                s.SendTimeout = 30000;
                HttpConn c = new HttpConn(slot, handler);
                c.Run();
            }
            catch (Exception e)
            {
                if (!stopping) Log.Limited("conn-ex", 10, "[http] connection error: " + e.GetType().Name + ": " + e.Message);
            }
            finally
            {
                try { s.Shutdown(SocketShutdown.Both); } catch (Exception) { }
                try { s.Close(); } catch (Exception) { }
                lock (connSync) conns.Remove(slot);
            }
        }
    }

    sealed class HttpConn
    {
        readonly Socket sock;
        readonly ConnSlot slot;
        readonly IHttpHandler handler;
        bool first = true; // first request on this connection: header deadline instead of the keep-alive idle time
        readonly IPAddress remote;
        readonly string remoteText;
        byte[] buf = new byte[HttpServer.MaxHeaderBytes + 4096];
        int len;   // valid bytes in buf
        int pos;   // consumed bytes

        public HttpConn(ConnSlot sl, IHttpHandler h)
        {
            slot = sl; sock = sl.S; handler = h;
            Socket s = sl.S;
            IPEndPoint ep = s.RemoteEndPoint as IPEndPoint;
            remote = ep != null ? ep.Address : IPAddress.None;
            if (remote.IsIPv4MappedToIPv6) remote = remote.MapToIPv4();
            remoteText = remote.ToString();
        }

        sealed class HttpFail : Exception
        {
            public readonly int Status;
            public HttpFail(int st, string why) : base(why) { Status = st; }
        }

        public void Run()
        {
            while (true)
            {
                HttpRequest req;
                slot.Busy = false;
                try
                {
                    req = ReadHead();
                    if (req == null) return;   // clean close / idle timeout
                }
                catch (HttpFail f)
                {
                    Log.Limited("httpfail:" + f.Status, 10, "[http] " + remoteText + " " + f.Status + ": " + f.Message);
                    TrySend(HttpResponse.Empty(f.Status), true);
                    return;
                }
                slot.Busy = true;

                HttpResponse resp = handler.OnHeaders(req);
                if (resp != null)
                {
                    if (resp.Status < 300) slot.Authed = true; // DELETE of a session (auth passed)
                    if (req.HasBody || !req.KeepAlive || resp.Status >= 400) resp.Close = true;
                    Send(resp);
                    if (resp.Close) return;
                    continue;
                }
                slot.Authed = true; // OnHeaders passed every check, incl. the bearer token

                try
                {
                    if (string.Equals(req.Header("Expect"), "100-continue", StringComparison.OrdinalIgnoreCase))
                        RawSend(Encoding.ASCII.GetBytes("HTTP/1.1 100 Continue\r\n\r\n"));
                    ReadBody(req);
                }
                catch (HttpFail f)
                {
                    Log.Limited("httpfail:" + f.Status, 10, "[http] " + remoteText + " " + f.Status + ": " + f.Message);
                    TrySend(HttpResponse.Empty(f.Status), true);
                    return;
                }

                resp = handler.OnRequest(req) ?? HttpResponse.Empty(500);
                if (!req.KeepAlive || resp.Status >= 400) resp.Close = true;
                Send(resp);
                if (resp.Close) return;
            }
        }

        // ---- reading ----

        int Fill(int timeoutMs)
        {
            if (pos > 0)
            {
                Buffer.BlockCopy(buf, pos, buf, 0, len - pos);
                len -= pos;
                pos = 0;
            }
            if (len >= buf.Length) return 0;
            sock.ReceiveTimeout = Math.Max(1, timeoutMs);
            int n;
            try { n = sock.Receive(buf, len, buf.Length - len, SocketFlags.None); }
            catch (SocketException e)
            {
                if (e.SocketErrorCode == SocketError.TimedOut || e.SocketErrorCode == SocketError.WouldBlock) return -2;
                return -1;
            }
            catch (ObjectDisposedException) { return -1; }
            if (n <= 0) return -1;
            len += n;
            return n;
        }

        HttpRequest ReadHead()
        {
            // Wait for the first byte of the next request: the header deadline on a new connection, else the keep-alive
            // idle timeout (review 2026-11-10: an idle new socket held a slot for 60 s).
            if (len - pos == 0)
            {
                int n = Fill(first ? HttpServer.HeaderTimeoutMs : HttpServer.IdleTimeoutMs);
                if (n <= 0) return null;
            }
            first = false;
            DateTime deadline = DateTime.UtcNow.AddMilliseconds(HttpServer.HeaderTimeoutMs);
            int end;
            while ((end = FindHeaderEnd()) < 0)
            {
                if (len - pos >= HttpServer.MaxHeaderBytes) throw new HttpFail(431, "request header section over 16 KiB");
                int left = (int)(deadline - DateTime.UtcNow).TotalMilliseconds;
                if (left <= 0) throw new HttpFail(408, "header timeout");
                int n = Fill(left);
                if (n == -2) throw new HttpFail(408, "header timeout");
                if (n < 0) return null;
            }
            int headLen = end - pos;
            if (headLen > HttpServer.MaxHeaderBytes) throw new HttpFail(431, "request header section over 16 KiB");
            string head = Latin1(buf, pos, headLen);
            pos = end + 4;
            return ParseHead(head);
        }

        int FindHeaderEnd()
        {
            for (int i = pos; i + 3 < len; i++)
                if (buf[i] == 13 && buf[i + 1] == 10 && buf[i + 2] == 13 && buf[i + 3] == 10) return i;
            return -1;
        }

        static string Latin1(byte[] b, int off, int n)
        {
            char[] c = new char[n];
            for (int i = 0; i < n; i++) c[i] = (char)b[off + i];
            return new string(c);
        }

        HttpRequest ParseHead(string head)
        {
            string[] lines = head.Split(new string[] { "\r\n" }, StringSplitOptions.None);
            string[] rl = lines[0].Split(' ');
            if (rl.Length != 3) throw new HttpFail(400, "bad request line");
            HttpRequest r = new HttpRequest();
            r.Method = rl[0];
            r.Target = rl[1];
            r.Version = rl[2];
            r.Remote = remote;
            r.RemoteText = remoteText;
            foreach (char ch in r.Method) if (ch < 'A' || ch > 'Z') throw new HttpFail(400, "bad method token");
            if (r.Version != "HTTP/1.1" && r.Version != "HTTP/1.0") throw new HttpFail(505, "unsupported HTTP version");
            if (r.Target.Length == 0 || r.Target[0] != '/') throw new HttpFail(400, "request target must be origin-form");
            int q = r.Target.IndexOf('?');
            r.Path = q >= 0 ? r.Target.Substring(0, q) : r.Target;

            if (lines.Length - 1 > HttpServer.MaxHeaders) throw new HttpFail(431, "more than 64 header fields");
            for (int i = 1; i < lines.Length; i++)
            {
                string l = lines[i];
                if (l.Length == 0) continue;
                if (l[0] == ' ' || l[0] == '\t') throw new HttpFail(400, "obsolete header folding");
                int c = l.IndexOf(':');
                if (c <= 0) throw new HttpFail(400, "bad header line");
                string name = l.Substring(0, c);
                foreach (char ch in name)
                    if (ch <= 0x20 || ch >= 0x7F || "()<>@,;:\\\"/[]?={}".IndexOf(ch) >= 0) throw new HttpFail(400, "bad header name");
                string val = l.Substring(c + 1).Trim(' ', '\t');
                foreach (char ch in val) if (ch == 0 || ch == '\r' || ch == '\n') throw new HttpFail(400, "bad header value");
                r.HeaderList.Add(new KeyValuePair<string, string>(name, val));
                if (r.Headers.ContainsKey(name))
                {
                    if (IsSingleton(name)) throw new HttpFail(400, "duplicate " + name + " header");
                    r.Headers[name] = r.Headers[name] + ", " + val;
                }
                else r.Headers[name] = val;
            }

            string conn = r.Header("Connection");
            if (r.Version == "HTTP/1.0") r.KeepAlive = false;
            if (conn != null && conn.IndexOf("close", StringComparison.OrdinalIgnoreCase) >= 0) r.KeepAlive = false;

            string te = r.Header("Transfer-Encoding");
            string cl = r.Header("Content-Length");
            if (te != null && cl != null) throw new HttpFail(400, "both Content-Length and Transfer-Encoding");
            if (te != null)
            {
                if (!string.Equals(te.Trim(), "chunked", StringComparison.OrdinalIgnoreCase)) throw new HttpFail(501, "unsupported Transfer-Encoding");
                r.HasBody = true;
            }
            else if (cl != null)
            {
                long n;
                if (cl.Length == 0 || cl.Length > 12 || !long.TryParse(cl, NumberStyles.None, CultureInfo.InvariantCulture, out n))
                    throw new HttpFail(400, "bad Content-Length");
                if (n > HttpServer.MaxBody) throw new HttpFail(413, "body over 1 MiB");
                r.HasBody = n > 0;
            }
            return r;
        }

        static bool IsSingleton(string name)
        {
            switch (name.ToLowerInvariant())
            {
                case "host":
                case "content-length":
                case "transfer-encoding":
                case "authorization":
                case "content-type":
                case "mcp-session-id":
                case "mcp-protocol-version":
                case "origin":
                    return true;
                default:
                    return false;
            }
        }

        void ReadBody(HttpRequest r)
        {
            string te = r.Header("Transfer-Encoding");
            if (te != null) { r.Body = ReadChunked(); return; }
            string cl = r.Header("Content-Length");
            int n = cl == null ? 0 : int.Parse(cl, CultureInfo.InvariantCulture);
            r.Body = ReadExact(n);
        }

        byte[] ReadExact(int n)
        {
            byte[] outb = new byte[n];
            int got = 0;
            DateTime deadline = DateTime.UtcNow.AddSeconds(30);
            while (got < n)
            {
                int avail = len - pos;
                if (avail > 0)
                {
                    int take = Math.Min(avail, n - got);
                    Buffer.BlockCopy(buf, pos, outb, got, take);
                    pos += take; got += take;
                    continue;
                }
                int left = (int)(deadline - DateTime.UtcNow).TotalMilliseconds;
                if (left <= 0) throw new HttpFail(408, "body timeout");
                int r = Fill(Math.Min(left, 10000));
                if (r == -2) throw new HttpFail(408, "body timeout");
                if (r < 0) throw new HttpFail(400, "connection closed in body");
            }
            return outb;
        }

        string ReadLine(int max)
        {
            DateTime deadline = DateTime.UtcNow.AddSeconds(30);
            while (true)
            {
                for (int i = pos; i + 1 < len; i++)
                {
                    if (buf[i] == 13 && buf[i + 1] == 10)
                    {
                        string l = Latin1(buf, pos, i - pos);
                        pos = i + 2;
                        return l;
                    }
                }
                if (len - pos > max) throw new HttpFail(400, "chunk line too long");
                int left = (int)(deadline - DateTime.UtcNow).TotalMilliseconds;
                if (left <= 0) throw new HttpFail(408, "body timeout");
                int r = Fill(Math.Min(left, 10000));
                if (r == -2) throw new HttpFail(408, "body timeout");
                if (r < 0) throw new HttpFail(400, "connection closed in chunked body");
            }
        }

        byte[] ReadChunked()
        {
            MemoryStream ms = new MemoryStream();
            while (true)
            {
                string line = ReadLine(1024);
                int semi = line.IndexOf(';');
                string hex = (semi >= 0 ? line.Substring(0, semi) : line).Trim();
                int size;
                if (hex.Length == 0 || hex.Length > 8 || !int.TryParse(hex, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out size) || size < 0)
                    throw new HttpFail(400, "bad chunk size");
                if (size == 0)
                {
                    // trailers until the empty line
                    int guardN = 0;
                    while (ReadLine(4096).Length != 0) if (++guardN > HttpServer.MaxHeaders) throw new HttpFail(400, "too many trailers");
                    return ms.ToArray();
                }
                if (ms.Length + size > HttpServer.MaxBody) throw new HttpFail(413, "body over 1 MiB");
                byte[] part = ReadExact(size);
                ms.Write(part, 0, part.Length);
                if (ReadLine(16).Length != 0) throw new HttpFail(400, "missing CRLF after chunk");
            }
        }

        // ---- writing ----

        void RawSend(byte[] data)
        {
            int off = 0;
            while (off < data.Length)
            {
                int n = sock.Send(data, off, data.Length - off, SocketFlags.None);
                if (n <= 0) throw new IOException("send failed");
                off += n;
            }
        }

        void TrySend(HttpResponse r, bool close)
        {
            r.Close = close;
            try { Send(r); } catch (Exception) { }
        }

        void Send(HttpResponse r)
        {
            StringBuilder h = new StringBuilder(256);
            h.Append("HTTP/1.1 ").Append(r.Status.ToString(CultureInfo.InvariantCulture)).Append(' ').Append(HttpResponse.Reason(r.Status)).Append("\r\n");
            int bodyLen = r.Body == null ? 0 : r.Body.Length;
            if (r.Status != 204 && r.Status >= 200) h.Append("Content-Length: ").Append(bodyLen.ToString(CultureInfo.InvariantCulture)).Append("\r\n");
            if (r.ContentType != null && bodyLen > 0) h.Append("Content-Type: ").Append(r.ContentType).Append("\r\n");
            h.Append("Cache-Control: no-store\r\n");
            h.Append("X-Content-Type-Options: nosniff\r\n");
            foreach (KeyValuePair<string, string> kv in r.Extra) h.Append(kv.Key).Append(": ").Append(kv.Value).Append("\r\n");
            if (r.Close) h.Append("Connection: close\r\n");
            h.Append("\r\n");
            byte[] head = Encoding.ASCII.GetBytes(h.ToString());
            if (r.Status == 204) bodyLen = 0;
            byte[] all = new byte[head.Length + bodyLen];
            Buffer.BlockCopy(head, 0, all, 0, head.Length);
            if (bodyLen > 0) Buffer.BlockCopy(r.Body, 0, all, head.Length, bodyLen);
            RawSend(all);
        }
    }
}
