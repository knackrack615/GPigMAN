# GPigMAN

By [Knackrack615](https://github.com/knackrack615).

A mod for the Steam version of **G-Force** (2009). It loads as `d3d9.dll` and adds an in-game menu for inspecting and
messing with the game: player, inventory, enemies, objects, levels. It also has optional display and frame-rate fixes.
An AI agent can drive it too, over MCP.

## Install

1. Get `d3d9.dll` and `gforce_fix.ini` from the Releases page, or build them yourself (see below).
2. Copy both into the game folder, next to `GForce.exe`. That's usually
   `C:\Program Files (x86)\Steam\steamapps\common\G-Force\`.
3. Start the game and press **Insert** to open the menu. Settings are in the Settings tab; Save writes them to
   `gforce_fix.ini`.

Back up your saves (`DATA0` to `DATA4` in the game folder) before you experiment, because the game autosaves.
To uninstall, delete `d3d9.dll`, `gforce_fix.ini` and `gforce_fix.log`.

Only the Steam release of `GForce.exe` is supported. On any other build, the game-specific features stay off.

## Build

You need Windows and Visual Studio 2022 (any edition, Community works) with the **Desktop development with C++**
workload.

- Mod: run `tools\d3d9proxy\build.cmd`. Output: `tools\d3d9proxy\out\d3d9.dll` and `gforce_fix.ini`.
- MCP bridge: run `tools\gpigmcp\build.cmd`. Output: `tools\gpigmcp\out\`. It only uses .NET Framework 4.8, which
  comes with Windows 10 and 11.

## Connect an AI agent (MCP)

`gpigmcp.exe` serves GPigMAN as an MCP server (Streamable HTTP), so an agent can read the game state and use the
menu's actions.

1. Copy `gpigmcp.exe`, `gpigmcp.exe.config` and `gpigmcp.ini` into `G-Force\gpigmcp\`.
2. Create a token: run `gpigmcp.exe --new-token` there, as your normal Windows user. Copy the token it prints.
3. In the game, open Settings and turn on **MCP server (AI assistant link)** and
   **MCP: start the bridge with the server**, then Save. You can also start `gpigmcp.exe` yourself instead.
4. Add the server to your agent. URL: `http://127.0.0.1:8765/mcp`. Header: `Authorization: Bearer <token>`.

Claude Code:

```
claude mcp add --transport http gpigman http://127.0.0.1:8765/mcp --header "Authorization: Bearer <token>"
```

Codex (`~/.codex/config.toml`, token in the `GPIGMAN_TOKEN` environment variable):

```toml
[mcp_servers.gpigman]
url = "http://127.0.0.1:8765/mcp"
bearer_token_env_var = "GPIGMAN_TOKEN"
```

OpenCode (token in the `GPIGMAN_TOKEN` environment variable):

```
opencode mcp add gpigman --url http://127.0.0.1:8765/mcp --header 'Authorization=Bearer {env:GPIGMAN_TOKEN}'
```

Any other MCP client that supports Streamable HTTP with a custom header works the same way.

**Agent on another PC:** in `gpigmcp.ini`, set `Bind` to this PC's LAN IP and `AllowRemote` to the agent PC's IP.
Then allow the port in an admin PowerShell and use `http://<this PC's IP>:8765/mcp`:

```powershell
New-NetFirewallRule -DisplayName "GPigMAN MCP" -Direction Inbound -Protocol TCP -LocalPort 8765 -RemoteAddress <agent PC IP> -Action Allow
```

Turning **MCP server** off in the menu disconnects the agent at once. Raw memory writes stay off unless you turn on
**MCP: allow raw memory writes**.

## License

AGPL-3.0-or-later, see [LICENSE](LICENSE) and [NOTICE](NOTICE). Anyone who shares a modified version, or runs one
as an online service, has to publish its source under the same license and keep the credit to Knackrack615. Dear
ImGui (`tools/d3d9proxy/imgui`) is MIT licensed, © Omar Cornut.
