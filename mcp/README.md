# SIMH MCP server

An agent drives a SIMH simulator with it: screen, keyboard, mouse, serial lines, SIMH commands.

- Each simulator serves MCP on a private socket: `/tmp/simh-<uid>/<pid>.sock`.
- `BIN/simh-mcp` is the MCP server that the agent starts. It finds the running simulators and passes each tool call to one.

## Quick start

1. Start a simulator: `BIN/microvax2 vax.ini`
2. Give the server to the agent: `claude mcp add simh -- /path/to/BIN/simh-mcp`

From a shell, without an agent:

```
simh-mcp list
simh-mcp tools
simh-mcp call --png shot.png screenshot '{"scale":0.5}'
simh-mcp call type-text '{"text":"SHOW SYSTEM\n"}'
```

## Tools

| Tools | Use |
|---|---|
| vm-list, vm-wait, vm-info | find a VM, wait for it, see its state |
| vm-power | pause, resume, reset, halt (the VAX Halt button), quit |
| screenshot, wait-screen | look at the screen, wait for a change |
| key, type-text | LK201 keys and text |
| mouse-move, mouse-click, mouse-button, mouse-drag, pointer-locate | the mouse |
| serial-connect, serial-write, serial-read, serial-expect | a console or terminal line on a TCP port |
| scp | SIMH commands: show, attach, detach, set, examine, deposit |
| steps | several tool calls in one |

## Environment

| Variable | Effect |
|---|---|
| `SIMH_MCP=0` | no MCP server |
| `SIMH_NAME` | the VM's name (default: its folder) |
| `SIMH_HEADLESS=1` | no window |
| `SIMH_MCP_BOOT` | the device that `vm-power reset` boots (default: CPU) |
| `SIMH_MCP_QUIET` | no start message |

## Build

```
make microvax2 simh-mcp TESTS=0
```

- `MCP=0` builds a simulator without the server.
- The server needs zlib and pthreads. It is not built on Windows.

## Files

| File | Content |
|---|---|
| `../sim_mcp.h` | what SIMH calls |
| `server.c`, `tools.c` | the server in the simulator, the tools |
| `machine.c`, `keys.c` | the link to SIMH: screen, keys, mouse, SCP commands |
| `bridge.c` | `simh-mcp` |
| `tools.json`, `instructions.txt` | tool list and guidance for the agent |
