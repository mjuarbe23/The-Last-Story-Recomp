"""External session telemetry for The Last Story launcher. No game-code hooks.

Uses psutil when installed; writes only process/system performance metrics.
All operations are synchronous and intended for Tk's existing 1.5s refresh loop.
"""
from __future__ import annotations
import csv
import datetime as dt
import json
from pathlib import Path
import time
import zipfile

try:
    import psutil
except ImportError:
    psutil = None

COLUMNS = ('timestamp','uptime_sec','pid','process_running','cpu_percent',
           'rss_mb','private_mb','threads','handles','read_mb','write_mb',
           'system_ram_percent','system_available_mb','swap_used_mb')


def timestamp():
    return dt.datetime.now().astimezone().isoformat(timespec='milliseconds')


class Session:
    def __init__(self, folder: Path, pid: int, game_log: Path, args: list[str], mode: str, native_logs: Path | None = None):
        self.folder = folder
        self.folder.mkdir(parents=True, exist_ok=False)
        self.pid = pid
        self.mode = mode
        self.game_log = game_log
        self.native_logs = native_logs
        self.created = time.monotonic()
        self.done = False
        self.last_sample = 0.0
        self.metrics = self.folder / 'telemetry.csv'
        self.markers = self.folder / 'events.log'
        self.summary = self.folder / 'session.json'
        self.data = {
            'version': '1.1', 'started_at': timestamp(), 'pid': pid,
            'mode': mode, 'command': args,
            'game_log': game_log.name,
            'has_psutil': psutil is not None,
            'scope': 'External process and host telemetry only; no internal script/event probes.',
        }
        self._write_summary()
        with self.metrics.open('w', newline='', encoding='utf-8') as f:
            csv.DictWriter(f, fieldnames=COLUMNS).writeheader()
        self.process = None
        if psutil:
            try:
                self.process = psutil.Process(pid)
                self.process.cpu_percent(None)
            except (psutil.Error, OSError):
                pass
        self.mark('Session started')

    def _write_summary(self):
        self.summary.write_text(json.dumps(self.data, indent=2), encoding='utf-8')

    def mark(self, message):
        message = ' '.join(str(message).split())[:400]
        if message:
            with self.markers.open('a', encoding='utf-8') as f:
                f.write(f'[{timestamp()}] +{time.monotonic()-self.created:.1f}s {message}\n')

    def sample(self, running):
        if self.done or self.mode == 'Off':
            return
        now = time.monotonic()
        interval = 2.0 if self.mode == 'Detailed' else 10.0
        if now - self.last_sample < interval:
            return
        self.last_sample = now
        row = dict.fromkeys(COLUMNS, '')
        row.update(timestamp=timestamp(), uptime_sec=round(now-self.created,1),
                   pid=self.pid, process_running=bool(running))
        if psutil:
            try:
                vm = psutil.virtual_memory()
                row['system_ram_percent'] = vm.percent
                row['system_available_mb'] = round(vm.available/1048576, 1)
                row['swap_used_mb'] = round(psutil.swap_memory().used/1048576, 1)
                if self.process:
                    with self.process.oneshot():
                        mem = self.process.memory_info()
                        row.update(cpu_percent=round(self.process.cpu_percent(None),1),
                                   rss_mb=round(mem.rss/1048576,1),
                                   private_mb=round(getattr(mem,'private',0)/1048576,1),
                                   threads=self.process.num_threads())
                        try: row['handles'] = self.process.num_handles()
                        except (AttributeError, psutil.Error): pass
                        try:
                            io = self.process.io_counters()
                            row['read_mb'] = round(io.read_bytes/1048576,1)
                            row['write_mb'] = round(io.write_bytes/1048576,1)
                        except (AttributeError, psutil.Error): pass
            except (psutil.Error, OSError):
                pass
        with self.metrics.open('a', newline='', encoding='utf-8') as f:
            csv.DictWriter(f, fieldnames=COLUMNS).writerow(row)

    def finish(self, exit_code):
        if self.done:
            return
        self.sample(False)
        self.mark(f'Process exited (code {exit_code})')
        self.data.update(ended_at=timestamp(), uptime_sec=round(time.monotonic()-self.created,1),
                         exit_code=exit_code)
        self._write_summary()
        self.done = True

    def detach(self):
        if not self.done:
            self.mark('Launcher closed while game still running; telemetry ended')
            self.data.update(monitor_detached_at=timestamp(), status='monitor_detached')
            self._write_summary()
            self.done = True

    def export(self):
        target = self.folder.with_suffix('.zip')
        with zipfile.ZipFile(target, 'w', compression=zipfile.ZIP_DEFLATED) as z:
            for p in (self.summary, self.metrics, self.markers, self.game_log):
                if p.is_file():
                    z.write(p, arcname=f'{self.folder.name}/{p.name}')
            if self.native_logs is not None:
                for name in ('Vulkan_Native.log', 'Vulkan_Unknown_GX_Shader_Registers.txt'):
                    p = self.native_logs / name
                    if p.is_file() and not p.is_symlink():
                        z.write(p, arcname=f'{self.folder.name}/vulkan/{name}')
        return target
