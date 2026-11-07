"""Call RedSquirrel's commands from Python: standard library only, no install.

    from redsquirrel_rs import RedSquirrel
    rs = RedSquirrel(r"C:\\tools\\rs.exe", repo=r"D:\\src\\APACE")
    print(rs.run("callers", symbol="AxisBase::TryStartCommand")["text"])
    picture = rs.run("explain_view", view="impact", target="AxisBase::TryStartCommand")["data"]

Each call runs `rs --json <command> name=value ...` and returns the parsed answer:
{"ok": bool, "text": str, "data": ..., "error": str}. Read-only commands only; RedSquirrel's tiers apply.
"""
import json
import subprocess


class RedSquirrel:
    def __init__(self, program, repo, data=None, refresh_index=False, timeout=120):
        self.program = program
        self.repo = repo
        self.data = data   # RedSquirrel's data folder; None is the user's default
        self.refresh_index = refresh_index
        self.timeout = timeout

    def run(self, command, **arguments):
        line = [self.program, "--repo", self.repo, "--json"]
        if self.data:
            line += ["--data", self.data]
        if not self.refresh_index:
            line.append("--no-index")
        line.append(command)
        for name, value in arguments.items():
            if isinstance(value, bool):
                value = "true" if value else "false"
            line.append(f"{name}={value}")
        done = subprocess.run(line, capture_output=True, text=True, encoding="utf-8", timeout=self.timeout)
        if not done.stdout.strip():
            return {"ok": False, "text": "", "data": None, "error": done.stderr.strip() or f"rs exited with {done.returncode}"}
        return json.loads(done.stdout)

    def index(self):
        """Update the index (quick when nothing changed)."""
        line = [self.program, "--repo", self.repo] + (["--data", self.data] if self.data else []) + ["index"]
        done = subprocess.run(line, capture_output=True, text=True, timeout=None)
        return done.stdout.strip()
