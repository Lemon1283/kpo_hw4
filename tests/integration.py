"""Run native binaries and a private Redis instance. Requires redis-server and redis-cli."""
import concurrent.futures
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.request
import urllib.error


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


build = Path(sys.argv[1]).resolve()
ports = {name: free_port() for name in ("redis", "orders", "payments")}
processes = {}


def start(name):
    if name == "redis":
        cmd = ["redis-server", "--bind", "127.0.0.1", "--port", str(ports[name]),
               "--appendonly", "yes", "--appendfsync", "always", "--save", ""]
    else:
        cmd = [str(build / name)]
    processes[name] = subprocess.Popen(cmd, cwd=folder, stdout=subprocess.DEVNULL,
        env=dict(os.environ, BIND_HOST="127.0.0.1", PORT=str(ports[name]), REDIS_HOST="127.0.0.1",
                 REDIS_PORT=str(ports["redis"]), DB_PATH=name + ".db"))
    for _ in range(100):
        if processes[name].poll() is not None:
            raise RuntimeError(name + " failed to start")
        try:
            with socket.create_connection(("127.0.0.1", ports[name]), timeout=.2):
                return
        except OSError:
            time.sleep(.05)
    raise RuntimeError(name + " startup timeout")


def stop(name):
    proc = processes.pop(name)
    proc.kill()
    proc.wait()


def redis(*args):
    return subprocess.check_output(["redis-cli", "-p", str(ports["redis"]), "--raw", *args],
                                   text=True).strip()


def api(path, body=None, code=200, user="alice"):
    port = ports["orders" if path.startswith("/orders") else "payments"]
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}",
        data=None if body is None else json.dumps(body).encode(),
        headers={"X-User-Id": user, "Content-Type": "application/json"})
    try:
        response = urllib.request.urlopen(req, timeout=10)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        data = json.load(response)
        assert response.status == code, (path, response.status, data)
        return data


def order(amount, user="alice"):
    result = api("/orders", {"amount": amount, "description": "Кружка"}, 201, user)
    assert result["status"] == "NEW"
    return result["id"]


def wait(check):
    for _ in range(200):
        if check():
            return
        time.sleep(.05)
    raise AssertionError("Timed out waiting for " + str(check))


def status(i, user="alice"):
    return api(f"/orders/{i}", user=user)["status"]


def balance():
    return api("/accounts/balance")["balance"]


def test():
    start("redis")
    start("orders")
    start("payments")
    api("/accounts/balance", code=404)
    api("/accounts/top-up", {"amount": 10}, 404)
    api("/orders", user="", code=400)
    api("/accounts", {}, 201)
    api("/accounts", {}, 409)
    for value in (0, -1, 0.1, True, "100", 2**63):
        api("/accounts/top-up", {"amount": value}, 400)
    api("/accounts/top-up", {"amount": 1000})
    with sqlite3.connect(Path(folder) / "orders.db") as db:
        db.execute("""CREATE TRIGGER reject_message BEFORE INSERT ON outbox
                      BEGIN SELECT RAISE(ABORT, 'outbox test failure'); END""")
        api("/orders", {"amount": 100, "description": "Rollback"}, 500)
        assert api("/orders") == []
        db.execute("DROP TRIGGER reject_message")
    print("OK: failed outbox insert rolled back the order", flush=True)

    first = order(300)
    wait(lambda: status(first) == "FINISHED")
    assert balance() == 700
    api(f"/orders/{first}", user="bob", code=404)
    missing = order(1, "bob")
    poor = order(701)
    wait(lambda: status(missing, "bob") == status(poor) == "CANCELLED")
    assert balance() == 700 and len(api("/orders")) == 2
    print("OK: API, ownership, success, no account, insufficient funds", flush=True)

    api("/accounts", {}, 201, "bob")
    api("/accounts/top-up", {"amount": 100}, 200, "bob")
    wait(lambda: redis("XLEN", "payment.requests") == "0")
    stop("payments")
    # Simulate delivery followed by a crash before ACK.
    event = json.dumps(dict(order_id=first, user_id="alice", amount=300))
    for _ in range(5):
        redis("XADD", "payment.requests", "*", "data", event)
    redis("XADD", "payment.requests", "*", "data",
          json.dumps(dict(order_id=missing, user_id="bob", amount=1)))
    redis("XREADGROUP", "GROUP", "market", "worker", "COUNT", "1", "STREAMS", "payment.requests", ">")
    assert redis("XPENDING", "payment.requests", "market").splitlines()[0] == "1"
    start("payments")
    wait(lambda: redis("XLEN", "payment.requests") == "0")
    assert balance() == 700
    assert api("/accounts/balance", user="bob")["balance"] == 100
    redis("XADD", "payment.results", "*", "data", json.dumps(dict(order_id=first, success=False)))
    wait(lambda: redis("XLEN", "payment.results") == "0")
    assert status(first) == "FINISHED" and status(missing, "bob") == "CANCELLED"
    print("OK: pending recovery, duplicate payments and final statuses", flush=True)

    stop("redis")
    delayed = order(100)
    assert status(delayed) == "NEW"
    stop("orders")
    start("redis")
    start("orders")
    wait(lambda: status(delayed) == "FINISHED")
    assert balance() == 600
    print("OK: broker outage and persistent orders outbox", flush=True)

    with concurrent.futures.ThreadPoolExecutor(12) as pool:
        jobs = [pool.submit(order, 50) if i % 2 else
                pool.submit(api, "/accounts/top-up", {"amount": 10}) for i in range(60)]
        ids = [job.result() for job in jobs][1::2]
    wait(lambda: all(o["status"] != "NEW" for o in api("/orders")))
    paid = sum(status(i) == "FINISHED" for i in ids)
    assert balance() == 600 + 300 - paid * 50 >= 0
    with sqlite3.connect(Path(folder) / "payments.db") as db:
        assert db.execute("SELECT COUNT(*) FROM inbox WHERE outcome IS NOT NULL").fetchone()[0] == 34
        assert db.execute("SELECT outcome FROM inbox WHERE order_id=?", (missing,)).fetchone()[0] == "NO_ACCOUNT"
    print("OK: 30 top-ups and 30 concurrent orders", flush=True)


with tempfile.TemporaryDirectory() as folder:
    try:
        test()
    finally:
        for name in list(processes)[::-1]:
            stop(name)
