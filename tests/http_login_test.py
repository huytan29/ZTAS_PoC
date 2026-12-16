"""Check HTTP access and local-only admin with isolated test data."""
import hashlib
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

root = Path(__file__).resolve().parent.parent
binary = root / "build/macos/ztas"

with tempfile.TemporaryDirectory(prefix="ztas-gate-test-") as tmp:
    test_dir = Path(tmp)
    (test_dir / "data").mkdir()
    salt = bytes.fromhex("00112233445566778899aabbccddeeff")
    password = "test-only-password"
    digest = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, 100000).hex()
    (test_dir / "data/users.json").write_text(json.dumps({"users": [{
        "username": "admin", "role": "admin", "password_hash":
        f"pbkdf2_sha256$100000${salt.hex()}${digest}", "allowed_device_ids": ["*"]
    }]}))
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        port = listener.getsockname()[1]
    env = os.environ.copy()
    env.update({"APP_TOKEN_SECRET": "test-secret-only-0123456789abcdef0123456789",
                "ZTAS_PORT": str(port), "ZTAS_BIND_ADDRESS": "127.0.0.1",
                "ZTAS_LOCATOR_ENABLED": "false", "ZTAS_TRUST_LOOPBACK_PROXY": "true",
                "ADMIN_LOGIN_FILE": str(root / "web/admin-login.html"),
                "CONNECT_DEVICE_FILE": str(root / "web/connect-device.html")})
    proc = subprocess.Popen([str(binary)], cwd=test_dir, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    def request(method, path, data=None, headers=None):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        body = json.dumps(data) if data is not None else None
        fields = {"Content-Type": "application/json", **(headers or {})}
        conn.request(method, path, body, fields)
        response = conn.getresponse()
        raw = response.read()
        result = (response.status, dict(response.getheaders()), raw)
        conn.close()
        return result
    try:
        for _ in range(100):
            try:
                if request("GET", "/health")[0] == 200:
                    break
            except OSError:
                time.sleep(.05)
        else:
            raise AssertionError("test server did not start")
        remote = {"X-Forwarded-For": "192.0.2.10"}
        assert request("GET", "/login", headers=remote)[0] == 200
        assert request("GET", "/admin/login", headers=remote)[0] == 403
        assert request("POST", "/api/connection-requests", {}, remote)[0] == 400
        assert request("POST", "/api/login", {}, remote)[0] == 401
        assert request("POST", "/api/access-code", {}, remote)[0] == 404
        status, _, body = request("POST", "/api/login", {"username": "admin", "password": password})
        assert status == 200, (status, body)
        assert request("POST", "/api/login", {"username": "admin", "password": password}, remote)[0] == 403
        print("isolated HTTP login: OK")
    finally:
        proc.terminate()
        proc.wait(timeout=5)

    # Direct HTTP mode: login through the machine's own LAN IP should count
    # as local admin. The forwarded header must be ignored in this mode.
    env.update({"ZTAS_BIND_ADDRESS": "0.0.0.0", "ZTAS_TRUST_LOOPBACK_PROXY": "false"})
    proc = subprocess.Popen([str(binary)], cwd=test_dir, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    def request_from(host, source=None, headers=None):
        conn = http.client.HTTPConnection(host, port, timeout=3, source_address=source)
        conn.request("POST", "/api/login", json.dumps({"username": "admin", "password": password}),
                     {"Content-Type": "application/json", **(headers or {})})
        response = conn.getresponse()
        result = (response.status, response.read())
        conn.close()
        return result
    try:
        for _ in range(100):
            try:
                if request("GET", "/health")[0] == 200:
                    break
            except OSError:
                time.sleep(.05)
        else:
            raise AssertionError("direct HTTP test server did not start")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("192.0.2.1", 9))
            lan_ip = probe.getsockname()[0]
        status, body = request_from(lan_ip)
        assert status == 200, ("admin through own LAN IP", status, body)
        status, body = request_from(lan_ip, headers={"X-Forwarded-For": "192.0.2.11"})
        assert status == 200, ("untrusted forwarded header ignored", status, body)
        print("direct LAN IP admin: OK; forwarded headers ignored")
    finally:
        proc.terminate()
        proc.wait(timeout=5)
