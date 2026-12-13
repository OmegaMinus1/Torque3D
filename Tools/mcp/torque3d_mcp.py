#!/usr/bin/env python3
"""MCP server for Torque3D's World Editor command port.

An AI assistant starts this (stdio, MCP protocol 2024-11-05 and later); it talks to the command port the game opens
on 127.0.0.1 (7311 by default) with -commandPort, or commandPortStart() in the console. Every port command becomes a
tool, named with _ for . (scene.info is scene_info); the list follows what can run now (a level loaded, the editor
open, something selected), and the assistant hears notifications/tools/list_changed when it changes. One more tool,
connect, is always there, so the order things start in doesn't matter.

    python3 torque3d_mcp.py [--port 7311]

Claude Code:  claude mcp add torque3d -- python3 /full/path/to/Tools/mcp/torque3d_mcp.py
Python 3.8 or later, nothing to install.
"""

import argparse
import json
import queue
import socket
import sys
import threading

PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")


class Port:
    """One connection to the command port: answers by id, events to a callback."""

    def __init__(self, port, on_event, on_closed):
        self.port = port
        self.on_event = on_event
        self.on_closed = on_closed
        self.sock = None
        self.next_id = 0
        self.waiting = {}
        self.lock = threading.Lock()
        self.hello = None

    @property
    def connected(self):
        return self.sock is not None

    def connect(self):
        if self.sock:
            return self.hello
        s = socket.create_connection(("127.0.0.1", self.port), timeout=5)
        s.settimeout(None)
        reader = s.makefile("r", encoding="utf-8", newline="\n")
        first = json.loads(reader.readline() or "null")
        if not isinstance(first, dict) or first.get("event") != "hello":
            s.close()
            raise ConnectionError("that port didn't say hello: is it the Torque3D command port?")
        self.sock = s
        self.hello = first.get("data", {})
        threading.Thread(target=self._read, args=(s, reader), daemon=True).start()
        return self.hello

    def _read(self, s, reader):
        try:
            for line in reader:
                line = line.strip()
                if not line:
                    continue
                try:
                    msg = json.loads(line)
                except ValueError:
                    continue
                if "event" in msg:
                    self.on_event(msg["event"], msg.get("data"))
                    continue
                with self.lock:
                    q = self.waiting.pop(msg.get("id"), None)
                if q:
                    q.put(msg)
        except OSError:
            pass
        with self.lock:
            if self.sock is s:
                self.sock = None
            for q in self.waiting.values():
                q.put({"ok": False, "error": "the game closed the connection"})
            self.waiting.clear()
        self.on_closed()

    def ask(self, cmd, args=None, timeout=30):
        if not self.sock:
            raise ConnectionError("not connected: call connect (start the game with -commandPort first)")
        q = queue.Queue()
        with self.lock:
            self.next_id += 1
            rid = self.next_id
            self.waiting[rid] = q
            line = json.dumps({"id": rid, "cmd": cmd, "args": args or {}}) + "\n"
            self.sock.sendall(line.encode("utf-8"))
        try:
            return q.get(timeout=timeout)
        except queue.Empty:
            with self.lock:
                self.waiting.pop(rid, None)
            return {"ok": False, "error": cmd + " got no answer in %d seconds" % timeout}


VEC3 = {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}


def schema_of(param):
    t = param.get("type", "string")
    if t == "number":
        s = {"type": "number"}
    elif t == "vec3":
        s = dict(VEC3, description="[x, y, z]")
    elif t == "number|vec3":
        s = {"anyOf": [{"type": "number"}, VEC3], "description": "one number for all three, or [x, y, z]"}
    elif t == "bool":
        s = {"type": "boolean"}
    elif t == "enum":
        s = {"type": "string", "enum": param.get("values", [])}
    elif t == "json":
        s = {"type": "object"}
    else:
        s = {"type": "string"}
    return s


def tool_of(cmd):
    props = {}
    required = []
    for p in cmd.get("params", []):
        props[p["name"]] = schema_of(p)
        if not p.get("optional"):
            required.append(p["name"])
    schema = {"type": "object", "properties": props}
    if required:
        schema["required"] = required
    return {
        "name": cmd["name"].replace(".", "_"),
        "description": cmd.get("help", "") + " (needs: %s)" % cmd.get("needs", "any"),
        "inputSchema": schema,
    }


CONNECT_TOOL = {
    "name": "connect",
    "description": "Connect to the Torque3D World Editor's command port (the game started with -commandPort, or "
                   "commandPortStart() typed in its console). The editing tools appear once connected. "
                   "Positions in metres with Z up, angles in degrees, colours 0 to 1.",
    "inputSchema": {"type": "object", "properties": {"port": {"type": "number", "description": "default 7311"}}},
}


class Server:
    def __init__(self, port):
        self.out_lock = threading.Lock()
        self.port = Port(port, self.on_event, self.on_closed)
        self.commands = {}   # tool name -> port command name
        self.tools = []
        self.list_lock = threading.Lock()
        self.initialized = False

    def send(self, msg):
        with self.out_lock:
            sys.stdout.write(json.dumps(msg) + "\n")
            sys.stdout.flush()

    def list_changed(self):
        if self.initialized:
            self.send({"jsonrpc": "2.0", "method": "notifications/tools/list_changed"})

    def refresh(self):
        tools, commands = [], {}
        if self.port.connected:
            answer = self.port.ask("commands")
            if answer.get("ok"):
                for c in answer["result"]["commands"]:
                    t = tool_of(c)
                    tools.append(t)
                    commands[t["name"]] = c["name"]
        with self.list_lock:
            changed = [t["name"] for t in tools] != [t["name"] for t in self.tools]
            self.tools, self.commands = tools, commands
        return changed

    def on_event(self, event, data):
        if event == "commands":
            # asked from another thread: this one is the port's reader, which must keep reading the answer
            threading.Thread(target=lambda: self.refresh() and self.list_changed(), daemon=True).start()

    def on_closed(self):
        with self.list_lock:
            self.tools, self.commands = [], {}
        self.list_changed()

    def call(self, name, args):
        if name == "connect":
            if args.get("port"):
                if self.port.connected and int(args["port"]) != self.port.port:
                    return "already connected to %d" % self.port.port, True
                self.port.port = int(args["port"])
            try:
                hello = self.port.connect()
            except (OSError, ValueError) as e:
                return ("couldn't reach 127.0.0.1:%d (%s): start the game with -commandPort, or type "
                        "commandPortStart(); in its console" % (self.port.port, e)), True
            self.refresh()
            self.list_changed()
            return json.dumps({"connected": hello, "tools": [t["name"] for t in self.tools]}), False
        with self.list_lock:
            cmd = self.commands.get(name)
        if cmd is None:
            if not self.port.connected:
                return "not connected: call connect first", True
            return "%s can't run now (what's selected or open changed): list the tools again" % name, True
        try:
            answer = self.port.ask(cmd, args)
        except OSError as e:
            return str(e), True
        if answer.get("ok"):
            return json.dumps(answer.get("result", {})), False
        return answer.get("error", "failed"), True

    def handle(self, msg):
        method = msg.get("method")
        mid = msg.get("id")
        params = msg.get("params") or {}
        if mid is None:   # a notification
            if method == "notifications/initialized":
                self.initialized = True
            return
        try:
            if method == "initialize":
                wanted = params.get("protocolVersion")
                result = {
                    "protocolVersion": wanted if wanted in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0],
                    "capabilities": {"tools": {"listChanged": True}},
                    "serverInfo": {"name": "torque3d-world-editor", "version": "1.0"},
                    "instructions": "Drives the Torque3D World Editor through its command port. Call connect "
                                    "first; the tools then follow what can run (a level loaded, the editor open, "
                                    "something selected). Every edit is an undo step in the editor.",
                }
                # try to connect now, quietly: the game may well not be running yet
                try:
                    self.port.connect()
                    self.refresh()
                except (OSError, ValueError):
                    pass
            elif method == "ping":
                result = {}
            elif method == "tools/list":
                with self.list_lock:
                    result = {"tools": [CONNECT_TOOL] + list(self.tools)}
            elif method == "tools/call":
                text, is_error = self.call(params.get("name", ""), params.get("arguments") or {})
                result = {"content": [{"type": "text", "text": text}], "isError": is_error}
            else:
                self.send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32601, "message": "no method " + str(method)}})
                return
            self.send({"jsonrpc": "2.0", "id": mid, "result": result})
        except Exception as e:   # one bad request mustn't end the server
            self.send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32603, "message": str(e)}})

    def run(self):
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except ValueError:
                self.send({"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "not JSON"}})
                continue
            if isinstance(msg, dict):
                threading.Thread(target=self.handle, args=(msg,), daemon=True).start()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", type=int, default=7311, help="the command port (default 7311)")
    Server(ap.parse_args().port).run()


if __name__ == "__main__":
    main()
