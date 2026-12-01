"""End-to-end check of the dashboard: one command starts everything, then asserts
what the API serves.

    python dashboard/e2e.py              # Postgres from docker compose (fresh volume)
    python dashboard/e2e.py --no-docker  # use a Postgres you already run (see E2E_DATABASE_URL)
    python dashboard/e2e.py --keep       # leave it all running afterwards, to click around

It starts, in order: Postgres, subscriber.py, the API (uvicorn), the web app
(vite dev server), then fake_engine.py, which plays one session (open a condor,
a risk rejection, close it for +$25, open a second, leave one order resting).
Then it checks /orders, /positions, /fills, /events and /pnl, presses the kill
switch (POST /kill -> KILL on the command socket -> the fake engine cancels the
resting order), and checks the web app serves the dashboard.

Everything runs on its own ports (below) and its own database, so it doesn't
touch a dev setup on the default ports. Exit code 0 means every check passed.

Needs: Python packages from api/requirements.txt, and web/node_modules (npm ci
runs automatically if missing). Docker for the default mode.
"""

import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

import psycopg

DASHBOARD = Path(__file__).resolve().parent
API_DIR = DASHBOARD / "api"
WEB_DIR = DASHBOARD / "web"
SCHEMA = DASHBOARD.parent / "docs" / "schema.sql"

PG_PORT = int(os.environ.get("E2E_PG_PORT", "55432"))
PUB_PORT = int(os.environ.get("E2E_PUB_PORT", "15555"))
CMD_PORT = int(os.environ.get("E2E_CMD_PORT", "15556"))
API_PORT = int(os.environ.get("E2E_API_PORT", "18000"))
WEB_PORT = int(os.environ.get("E2E_WEB_PORT", "15173"))
COMPOSE_PROJECT = "condor-e2e"

API = f"http://127.0.0.1:{API_PORT}"
WEB = f"http://127.0.0.1:{WEB_PORT}"


class CheckFailed(Exception):
    pass


# ---------- small helpers ----------


def say(msg: str) -> None:
    print(f"[e2e] {msg}", flush=True)


def http(method: str, url: str, body: dict | None = None, timeout: float = 5) -> tuple[int, str]:
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as res:
            return res.status, res.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def get_json(path: str):
    status, text = http("GET", API + path)
    if status != 200:
        raise CheckFailed(f"GET {path} returned {status}: {text[:300]}")
    return json.loads(text)


def wait_for(what: str, condition, timeout: float, interval: float = 0.25):
    """Poll condition() until it returns something truthy; ignore errors meanwhile."""
    deadline = time.monotonic() + timeout
    last_error = None
    while time.monotonic() < deadline:
        try:
            result = condition()
            if result:
                return result
        except (OSError, CheckFailed, ValueError) as e:
            last_error = e
        time.sleep(interval)
    raise CheckFailed(f"timed out after {timeout:.0f}s waiting for {what}" + (f" ({last_error})" if last_error else ""))


def check(description: str, ok: bool, detail: str = "") -> None:
    if not ok:
        raise CheckFailed(f"{description}: {detail}")
    say(f"ok   {description}")


def stop_on_signal(signum, frame):
    raise KeyboardInterrupt


def ports_free() -> None:
    """Fail early and clearly if another run (or a dev setup) holds one of our ports."""
    ports = {"engine PUB": PUB_PORT, "engine commands": CMD_PORT, "API": API_PORT, "web": WEB_PORT}
    for name, port in ports.items():
        with socket.socket() as s:
            if s.connect_ex(("127.0.0.1", port)) == 0:
                raise CheckFailed(f"port {port} ({name}) is already in use; is another e2e run still going?")


# ---------- the services ----------


class Services:
    def __init__(self, use_docker: bool, keep: bool):
        self.use_docker = use_docker
        self.keep = keep
        self.procs: list[tuple[str, subprocess.Popen, Path]] = []
        self.logdir = Path(tempfile.mkdtemp(prefix="condor-e2e-"))
        self.database_url = ""
        self.compose_started = False  # only tear down what this run started

    def env(self, **extra: str) -> dict:
        return {**os.environ, "DATABASE_URL": self.database_url, "PYTHONUNBUFFERED": "1", **extra}

    def start(self, name: str, cmd: list[str], cwd: Path, env: dict) -> None:
        log = self.logdir / f"{name}.log"
        proc = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=log.open("w"), stderr=subprocess.STDOUT,
                                start_new_session=True)
        self.procs.append((name, proc, log))
        say(f"started {name} (pid {proc.pid}), log: {log}")

    def assert_running(self) -> None:
        for name, proc, log in self.procs:
            if proc.poll() is not None:
                raise CheckFailed(f"{name} exited with code {proc.returncode}; see {log}")

    # ---- Postgres ----

    def start_postgres(self) -> None:
        if self.use_docker:
            say(f"starting Postgres with docker compose (project {COMPOSE_PROJECT}, port {PG_PORT}, fresh volume)")
            env = {**os.environ, "POSTGRES_PORT": str(PG_PORT)}
            compose = ["docker", "compose", "-p", COMPOSE_PROJECT]
            subprocess.run(compose + ["down", "-v"], cwd=DASHBOARD, env=env, check=True, capture_output=True)
            self.compose_started = True
            subprocess.run(compose + ["up", "-d", "--wait"], cwd=DASHBOARD, env=env, check=True)
            self.database_url = f"postgresql://condor:condor@localhost:{PG_PORT}/condor"
            # The image applies schema.sql with a temporary server that only listens on a
            # socket, and the healthcheck can pass during that. Wait for TCP and the tables.
            wait_for("Postgres on TCP with docs/schema.sql applied", self.schema_ready, 60)
        else:
            self.database_url = os.environ.get(
                "E2E_DATABASE_URL", "postgresql://condor:condor@localhost:5432/condor_e2e")
            server, db = self.database_url.rsplit("/", 1)
            say(f"recreating database {db} on {server} and applying docs/schema.sql")
            with psycopg.connect(f"{server}/postgres", autocommit=True) as admin:
                admin.execute(f"DROP DATABASE IF EXISTS {db} WITH (FORCE)")
                admin.execute(f"CREATE DATABASE {db}")
            with psycopg.connect(self.database_url, autocommit=True) as conn:
                conn.execute(SCHEMA.read_text())

    def schema_ready(self) -> bool:
        try:
            with psycopg.connect(self.database_url, connect_timeout=3) as conn:
                return conn.execute("SELECT to_regclass('public.closed_trades') IS NOT NULL").fetchone()[0]
        except psycopg.OperationalError:
            return False

    def stop_postgres(self) -> None:
        if self.compose_started:
            env = {**os.environ, "POSTGRES_PORT": str(PG_PORT)}
            subprocess.run(["docker", "compose", "-p", COMPOSE_PROJECT, "down", "-v"], cwd=DASHBOARD, env=env,
                           capture_output=True)

    # ---- everything ----

    def start_all(self) -> None:
        self.start_postgres()
        engine = {"ENGINE_PUB_ADDR": f"tcp://127.0.0.1:{PUB_PORT}", "ENGINE_CMD_ADDR": f"tcp://127.0.0.1:{CMD_PORT}"}

        self.start("subscriber", [sys.executable, "subscriber.py"], API_DIR, self.env(**engine))
        self.start("api", [sys.executable, "-m", "uvicorn", "main:app", "--host", "127.0.0.1", "--port", str(API_PORT)],
                   API_DIR, self.env(**engine, DASHBOARD_ORIGINS=f"{WEB},http://localhost:{WEB_PORT}"))

        npm = shutil.which("npm")
        if not npm:
            raise CheckFailed("npm not found; install Node.js 18+")
        if not (WEB_DIR / "node_modules").exists():
            say("web/node_modules missing, running npm ci")
            subprocess.run([npm, "ci"], cwd=WEB_DIR, check=True)
        self.start("web", [npm, "run", "dev", "--", "--host", "127.0.0.1", "--port", str(WEB_PORT), "--strictPort"],
                   WEB_DIR, self.env(VITE_API_URL=API))

        wait_for("API /health to report the database", lambda: get_json("/health").get("db") == "ok", 30)
        wait_for("web app to serve", lambda: http("GET", WEB + "/")[0] == 200, 60)
        self.assert_running()

        self.start("fake_engine", [sys.executable, "fake_engine.py", "--pub", engine["ENGINE_PUB_ADDR"],
                                   "--cmd", engine["ENGINE_CMD_ADDR"]], API_DIR, self.env())

    def stop_all(self) -> None:
        for name, proc, _ in reversed(self.procs):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
        for name, proc, _ in reversed(self.procs):
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
        self.stop_postgres()

    def dump_logs(self) -> None:
        for name, _, log in self.procs:
            text = log.read_text(errors="replace").strip().splitlines()
            print(f"\n----- {name} (last 40 lines of {log}) -----")
            print("\n".join(text[-40:]) or "(empty)")


# ---------- the checks ----------


def run_checks() -> None:
    by_id = wait_for(
        "the fake engine session to reach the API (order E-46 ACKED)",
        lambda: (lambda o: o if o.get("E-46", {}).get("state") == "ACKED" else None)(
            {x["order_id"]: x for x in get_json("/orders?strategy_id=condor")}),
        30,
    )

    condor = by_id.get("E-42", {})
    check("condor E-42 shows up in /orders as FILLED at a 0.40 credit",
          condor.get("state") == "FILLED" and condor.get("avg_price") == 0.40 and condor.get("filled_qty") == 1,
          json.dumps(condor))
    check("E-43 is RISK_REJECTED with reason MAX_EXPOSURE",
          by_id.get("E-43", {}).get("state") == "RISK_REJECTED" and by_id["E-43"].get("reason") == "MAX_EXPOSURE",
          json.dumps(by_id.get("E-43")))
    check("/orders has all five orders", sorted(by_id) == ["E-42", "E-43", "E-44", "E-45", "E-46"], str(sorted(by_id)))

    positions = get_json("/positions?strategy_id=condor")
    expiries = {p["instrument"]["expiry"] for p in positions["positions"]}
    check("/positions shows the open Dec 18 condor (4 legs) and $25 realized",
          len(positions["positions"]) == 4 and expiries == {"2026-12-18"} and positions["realized_pnl"] == 25.0,
          json.dumps(positions)[:300])

    fills = get_json("/fills?strategy_id=condor")
    check("/fills has the three fills at their net prices",
          [(f["order_id"], f["price"]) for f in fills] == [("E-45", 0.52), ("E-44", 0.15), ("E-42", 0.40)],
          json.dumps(fills)[:300])

    fill_events = get_json("/events?type=FILL")
    check("/events logged a FILL for each filled order",
          sorted(e["order_id"] for e in fill_events) == ["E-42", "E-44", "E-45"], json.dumps(fill_events)[:300])

    pnl = get_json("/pnl?strategy_id=condor")
    trade = pnl["trades"][0] if pnl["trades"] else {}
    check("/pnl has one closed condor: $40 credit in, $15 to close, +$25",
          len(pnl["trades"]) == 1 and trade.get("entry_credit") == 40.0 and trade.get("exit_debit") == 15.0
          and trade.get("realized_pnl") == 25.0 and trade.get("expiry") == "2026-11-06", json.dumps(pnl)[:400])
    check("/pnl curve has a point per position update (3) ending at +$25",
          len(pnl["history"]) == 3 and pnl["history"][-1]["realized_pnl"] == 25.0, json.dumps(pnl["history"]))

    status, text = http("POST", API + "/kill", {"reason": "e2e"})
    check("POST /kill is accepted by the engine's command socket", status == 200, f"{status} {text[:200]}")
    wait_for("KILL to cancel the resting order E-46",
             lambda: {x["order_id"]: x for x in get_json("/orders?strategy_id=condor")}["E-46"]["state"] == "CANCELLED",
             10)
    say("ok   KILL cancelled E-46 (CANCEL_REQUESTED -> CANCELLED)")
    commands = get_json("/events?type=COMMAND")
    check("the KILL is logged as a COMMAND event",
          any(e["payload"].get("topic") == "KILL" and e["payload"].get("reason") == "e2e" for e in commands),
          json.dumps(commands)[:300])

    status, html = http("GET", WEB + "/")
    check("the web app serves the dashboard", status == 200 and "Condor Dashboard" in html and 'id="root"' in html,
          f"{status} {html[:200]}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Dashboard end-to-end check")
    parser.add_argument("--no-docker", action="store_true", help="use an existing Postgres (E2E_DATABASE_URL)")
    parser.add_argument("--keep", action="store_true", help="leave everything running afterwards")
    args = parser.parse_args()

    # Ctrl-C, kill and CI cancellation all stop every service started below.
    signal.signal(signal.SIGINT, stop_on_signal)
    signal.signal(signal.SIGTERM, stop_on_signal)

    services = Services(use_docker=not args.no_docker, keep=args.keep)
    ok = False
    try:
        ports_free()
        services.start_all()
        run_checks()
        ok = True
        say("all checks passed")
        if args.keep:
            say(f"still running: dashboard {WEB}, API {API}. Ctrl-C to stop.")
            while True:
                time.sleep(1)
    except CheckFailed as e:
        say(f"FAILED {e}")
        services.dump_logs()
    except subprocess.CalledProcessError as e:
        say(f"FAILED command {' '.join(map(str, e.cmd))} exited with {e.returncode}")
        services.dump_logs()
    except psycopg.OperationalError as e:
        say(f"FAILED could not reach Postgres: {e}")
    except KeyboardInterrupt:
        say("stopping")
    finally:
        # A second Ctrl-C must not cut the cleanup short.
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        services.stop_all()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
