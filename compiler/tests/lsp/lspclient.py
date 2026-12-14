"""A small language server client over a geas lsp process, standard library
only. A reader thread splits the server's output into frames and queues
each message, so every wait has a deadline and a server that stops
answering fails the case instead of hanging the gate.
"""

import json
import os
import queue
import subprocess
import threading
import time

TIMEOUT = float(os.environ.get("LSP_TIMEOUT", "20"))


class ServerGone(Exception):
    """The server closed its output or missed a deadline."""


def frame(body):
    """Frames a JSON text or raw bytes with a Content-Length header."""
    data = body if isinstance(body, bytes) else body.encode()
    return b"Content-Length: %d\r\n\r\n" % len(data) + data


def file_uri(path):
    """The file URI of a path, every byte outside the unreserved set escaped."""
    safe = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~/")
    full = os.path.abspath(path).encode()
    return "file://" + "".join(chr(b) if b in safe else "%%%02X" % b for b in full)


class Client:
    """One geas lsp process and the messages it has sent."""

    def __init__(self, geas, encodings=None, cwd=None):
        self.proc = subprocess.Popen(
            [geas, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, cwd=cwd)
        self.messages = queue.Queue()
        self.pending = []
        self.next_id = 1
        self.encodings = encodings
        self.stderr = b""
        threading.Thread(target=self._read, daemon=True).start()
        self.drainer = threading.Thread(target=self._drain, daemon=True)
        self.drainer.start()

    def _drain(self):
        self.stderr = self.proc.stderr.read()

    def _read(self):
        out = self.proc.stdout
        while True:
            length = None
            while True:
                line = out.readline()
                if not line:
                    self.messages.put(None)
                    return
                line = line.strip()
                if not line:
                    break
                name, _, value = line.partition(b":")
                if name.strip().lower() == b"content-length":
                    length = int(value.strip())
            self.messages.put(json.loads(out.read(length)))

    def write(self, data):
        try:
            self.proc.stdin.write(data)
            self.proc.stdin.flush()
        except BrokenPipeError:
            pass

    def send(self, message):
        message = dict(message, jsonrpc="2.0")
        self.write(frame(json.dumps(message)))

    def notify(self, method, params=None):
        self.send({"method": method, "params": params or {}})

    def request(self, method, params=None):
        """Sends a request and returns its id without waiting."""
        ident = self.next_id
        self.next_id += 1
        message = {"id": ident, "method": method}
        if params is not None:
            message["params"] = params
        self.send(message)
        return ident

    def next_message(self, deadline):
        left = deadline - time.monotonic()
        try:
            message = self.messages.get(timeout=max(left, 0.01))
        except queue.Empty:
            raise ServerGone("no message before the deadline")
        if message is None:
            self.messages.put(None)
            raise ServerGone("the server closed its output")
        return message

    def response(self, ident, timeout=TIMEOUT):
        """Waits for the reply to ident, keeping every notification before it."""
        deadline = time.monotonic() + timeout
        while True:
            message = self.next_message(deadline)
            if "method" not in message and message.get("id") == ident:
                return message
            self.pending.append(message)

    def call(self, method, params=None, timeout=TIMEOUT):
        return self.response(self.request(method, params), timeout)

    def barrier(self):
        """Every message since the last barrier, held behind a request the
        server answers only after all of them."""
        reply = self.call("geas/barrier")
        assert reply["error"]["code"] == -32601, reply
        taken, self.pending = self.pending, []
        return taken

    def initialize(self):
        general = {} if self.encodings is None else {"positionEncodings": self.encodings}
        reply = self.call("initialize", {"processId": None, "rootUri": None,
                                         "capabilities": {"general": general}})
        self.notify("initialized")
        return reply

    def open(self, path, text=None, uri=None, version=1):
        uri = uri or file_uri(path)
        if text is None:
            with open(path, encoding="utf-8") as handle:
                text = handle.read()
        self.notify("textDocument/didOpen", {"textDocument": {
            "uri": uri, "languageId": "geas", "version": version, "text": text}})
        return uri

    def change(self, uri, text, version):
        self.notify("textDocument/didChange", {
            "textDocument": {"uri": uri, "version": version},
            "contentChanges": [{"text": text}]})

    def change_ranges(self, uri, changes, version):
        """Sends a didChange holding every change given, ranged or whole."""
        self.notify("textDocument/didChange", {
            "textDocument": {"uri": uri, "version": version}, "contentChanges": changes})

    def at(self, method, uri, position, **extra):
        """A request at a position, its result or its error."""
        params = dict(extra, textDocument={"uri": uri},
                      position={"line": position[0], "character": position[1]})
        reply = self.call(method, params)
        return reply.get("result") if "error" not in reply else reply

    def definition(self, uri, position):
        return self.at("textDocument/definition", uri, position)

    def hover(self, uri, position):
        return self.at("textDocument/hover", uri, position)

    def references(self, uri, position, declaration=True):
        return self.at("textDocument/references", uri, position,
                       context={"includeDeclaration": declaration})

    def close_document(self, uri):
        self.notify("textDocument/didClose", {"textDocument": {"uri": uri}})

    def stop(self, timeout=TIMEOUT):
        """Shuts down and exits, returning the exit code."""
        self.call("shutdown")
        self.notify("exit")
        return self.wait(timeout)

    def wait(self, timeout=TIMEOUT):
        try:
            self.proc.stdin.close()
        except BrokenPipeError:
            pass
        try:
            code = self.proc.wait(timeout=timeout)
            # The standard error a caller reads next is all of it
            self.drainer.join(timeout)
            return code
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            raise ServerGone("the server did not exit before the deadline")


def published(messages):
    """The last diagnostics published per URI among messages."""
    found = {}
    for message in messages:
        if message.get("method") == "textDocument/publishDiagnostics":
            found[message["params"]["uri"]] = message["params"]["diagnostics"]
    return found


def width(char, encoding):
    """How many units one character counts in an encoding."""
    if encoding == "utf-8":
        return len(char.encode())
    return 2 if ord(char) > 0xFFFF else 1


def position_of(text, index, encoding):
    """The line and character of a string index."""
    line = text.count("\n", 0, index)
    start = text.rfind("\n", 0, index) + 1
    return line, sum(width(c, encoding) for c in text[start:index])


def index_of(text, line, character, encoding):
    """The string index of a position the way geas lsp reads one: a line
    past the last is the end, a character past the line's end is that end,
    and a character inside a scalar rounds back to its start."""
    cursor = 0
    for _ in range(max(line, 0)):
        found = text.find("\n", cursor)
        if found < 0:
            return len(text)
        cursor = found + 1
    units = 0
    while cursor < len(text) and text[cursor] != "\n":
        step = width(text[cursor], encoding)
        if units + step > character:
            break
        units += step
        cursor += 1
    return cursor
