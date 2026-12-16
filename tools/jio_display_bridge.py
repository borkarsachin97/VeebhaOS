#!/usr/bin/env python3
import socket, json, sys, time, subprocess

def inject_overlay():
    subprocess.run(["adb", "forward", "tcp:2828", "tcp:2828"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    s = socket.socket()
    s.connect(("localhost", 2828))
    s.recv(1024)

    def send_cmd(msg_id, name, params={}):
        msg = json.dumps([0, msg_id, name, params])
        wire = f"{len(msg)}:{msg}".encode()
        s.sendall(wire)
        resp = b""
        while True:
            chunk = s.recv(65536)
            if not chunk: break
            resp += chunk
            if b":" in resp:
                l_str, rest = resp.split(b":", 1)
                try:
                    length = int(l_str)
                    if len(rest) >= length:
                        return json.loads(rest[:length].decode())
                except:
                    pass

    send_cmd(1, "newSession", {"capabilities": {}})
    send_cmd(2, "switchToWindow", {"name": "1-b2g"})
    send_cmd(3, "setContext", {"value": "chrome"})

    js_code = """
    return (function() {
        let doc = window.document;
        let old = doc.getElementById("fplinux-container");
        if (old) old.remove();

        // Prevent display from sleeping or dimming (Wake Lock)
        try {
            if (window.navigator.requestWakeLock) {
                window._screen_wake_lock = window.navigator.requestWakeLock('screen');
            }
            if (window.navigator.mozSettings) {
                window.navigator.mozSettings.createLock().set({'screen.timeout': 0});
            }
            if (navigator.mozPower) {
                navigator.mozPower.screenEnabled = true;
                navigator.mozPower.screenBrightness = 1.0;
            }
        } catch(e) {}

        if (window._fplinux_ws) {
            try { window._fplinux_ws.close(); } catch(e) {}
        }

        let container = doc.createElement("div");
        container.id = "fplinux-container";
        container.style.position = "fixed";
        container.style.top = "0";
        container.style.left = "0";
        container.style.width = "100vw";
        container.style.height = "100vh";
        container.style.zIndex = "2147483647";
        container.style.backgroundColor = "#000000";
        container.style.overflow = "hidden";

        container.tabIndex = 0;
        let canvas = doc.createElement("canvas");
        canvas.id = "fplinux-canvas";
        canvas.width = 240;
        canvas.height = 320;
        canvas.style.width = "100vw";
        canvas.style.height = "100vh";
        canvas.style.imageRendering = "pixelated";
        canvas.tabIndex = 1;
        container.appendChild(canvas);
        doc.body.appendChild(container);
        try { canvas.focus(); window.focus(); } catch(e) {}

        let ctx = canvas.getContext("2d");
        let imgData = ctx.createImageData(240, 320);

        // Key code mapping from KaiOS / Gecko keys to Linux event codes
        const keyMap = {
            "ArrowUp": 103,
            "ArrowDown": 108,
            "ArrowLeft": 105,
            "ArrowRight": 106,
            "Enter": 28,
            "Select": 352,
            "Accept": 352,
            "SoftLeft": 183,
            "SoftRight": 184,
            "F1": 183,
            "F2": 184,
            "Call": 169,
            "Backspace": 14,
            "EndCall": 116,
            "0": 11, "1": 2, "2": 3, "3": 4, "4": 5,
            "5": 6, "6": 7, "7": 8, "8": 9, "9": 10,
            "*": 522, "#": 523
        };

        function resolveCode(e) {
            let code = keyMap[e.key] || keyMap[e.code];
            if (!code) {
                if (e.keyCode === 38) code = 103;
                else if (e.keyCode === 40) code = 108;
                else if (e.keyCode === 37) code = 105;
                else if (e.keyCode === 39) code = 106;
                else if (e.keyCode === 13) code = 28;
                else if (e.keyCode === 113 || e.keyCode === 115) code = 183;
                else if (e.keyCode === 114 || e.keyCode === 116) code = 184;
                else if (e.keyCode === 8) code = 14;
            }
            return code;
        }

        let ws = null;
        window._fplinux_frame_count = 0;
        function connect() {
            if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
                return;
            }
            try {
                ws = new WebSocket("ws://127.0.0.1:9090");
            } catch(e) {
                setTimeout(connect, 1000);
                return;
            }
            window._fplinux_ws = ws;
            ws.binaryType = "arraybuffer";

            ws.onopen = function() {
                console.log("[FPLinux] Connected to display bridge!");
            };

            ws.onmessage = function(e) {
                if (e.data && (e.data.byteLength === 307200 || (e.data.constructor && e.data.constructor.name === "ArrayBuffer") || e.data instanceof ArrayBuffer)) {
                    try {
                        let src = new Uint8Array(e.data);
                        window._fplinux_frame_count++;
                        imgData.data.set(src);
                        ctx.putImageData(imgData, 0, 0);
                    } catch(err) {
                        console.error("[FPLinux] render err:", err);
                    }
                }
            };

            ws.onerror = function(err) {
                console.log("[FPLinux] WS error");
            };

            ws.onclose = function(e) {
                console.log("[FPLinux] WS closed; retrying in 1s...");
                ws = null;
                window._fplinux_ws = null;
                setTimeout(connect, 1000);
            };
        }

        window.addEventListener("keydown", function(e) {
            let code = resolveCode(e);
            console.log("[FPLinux] KeyDown: key=" + e.key + " code=" + e.code + " keyCode=" + e.keyCode + " -> " + code);
            if (code && ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ k: code, p: 1 }));
                e.preventDefault();
                e.stopPropagation();
            }
        }, true);

        window.addEventListener("keyup", function(e) {
            let code = resolveCode(e);
            console.log("[FPLinux] KeyUp: key=" + e.key + " code=" + e.code + " keyCode=" + e.keyCode + " -> " + code);
            if (code && ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify({ k: code, p: 0 }));
                e.preventDefault();
                e.stopPropagation();
            }
        }, true);

        connect();
        return "FPLinux display canvas injected in chrome context!";
    })();
    """

    res = send_cmd(4, "executeScript", {"script": js_code})
    s.close()
    print("Overlay injection result:", res)

if __name__ == "__main__":
    inject_overlay()
