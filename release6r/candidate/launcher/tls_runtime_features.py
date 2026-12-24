"""Compiled-feature detection for our *local* The Last Story wiiboot PE build.

An exact SHA-256 is appropriate for detecting changes, NOT for identifying
capabilities that survive recompilation. Inspect linked PE data sections for
strings from the known, opt-in TLS runtime patches. Do not scan file overlays,
debug information, comments, or launcher metadata. This is a conservative
capability check, not cryptographic attestation or a gameplay test.

All optional features default to False if the PE format, probe, or filesystem
cannot be verified. Existing known-good SHA markers remain valid fallbacks.
"""
from __future__ import annotations

from functools import lru_cache
import hashlib
from pathlib import Path
import struct

PROBE_VERSION = '0.8.6'

# These strings live in compiled C/C++ code or shader source, not Python.
# Use separate, unambiguous anchors for every feature.
SIGNATURES = {
    'bloom': (
        b'TLS_BLOOM_MODE\x00',
        b'video: TLS enhanced original glow mode=%s target=%dx%d gain=%.2f\x00',
    ),
    'fsr1': (
        b'TLS_FSR1_MODE\x00',
        b'video: TLS FSR1 shader failure; scaled blit fallback\x00',
    ),
    'cas': (
        b'TLS_CAS\x00',
        b'video: TLS CAS enabled (AMD FidelityFX CAS sharpen-only kernel)\x00',
    ),
    'postprocess_staging': (
        b'TLS_POSTPROCESS_TEST\x00',
        b'video: TLS postprocess staging input %dx%d\x00',
    ),
    'texture_filters': (
        b'TLS_TEXTURE_FILTER\x00',
        b'TLS_ANISOTROPY\x00',
        b'bilinear\x00',
        b'trilinear\x00',
    ),
    'fxaa': (
        b'TLS_FXAA\x00',
        b'video: TLS FXAA enabled (presentation-only)\x00',
    ),
    'smaa': (
        b'TLS_SMAA\x00',
        b'video: TLS SMAA 1x High initialized (official three-pass reference)\x00',
        b'#define SMAA_PRESET_HIGH\n',
    ),
    'controller_remap': (
        b'TLS_PADMAP\x00',
        b'lefttrigger\x00',
        b'righttrigger\x00',
    ),
    'audio_studio': (
        b'TLS_MASTER_VOLUME\x00',
        b'TLS_AUDIO_DEVICE\x00',
        b'audio: master volume %d%%\x00',
    ),
}

_MARKERS = {
    'postprocess_staging': 'builds/postprocess-staging/wiiboot.sha256',
    'texture_filters': 'builds/graphics-phase1/wiiboot.sha256',
    'fxaa': 'builds/fxaa-phase2/wiiboot.sha256',
    'smaa': 'builds/smaa-phase3/wiiboot.sha256',
    'controller_remap': 'builds/controls-phase4/wiiboot.sha256',
    'audio_studio': 'builds/audio-phase5/wiiboot.sha256',
}
_MAX_DATA_SECTION = 256 * 1024 * 1024
_MAX_SECTIONS = 96


def _read_cstrings_in_pe_data(exe: Path):
    """Yield the linked, initialized PE data sections used for C/C++ strings.

    By design, do not scan the appended overlay, debug-only sections, or
    strings that happen to be present in source/installer metadata.
    """
    with exe.open('rb') as f:
        f.seek(0, 2)
        length = f.tell()
        if length < 512:
            raise ValueError('Executable is too small to be a Windows PE')
        f.seek(0)
        if f.read(2) != b'MZ':
            raise ValueError('Not a Windows PE (MZ header missing)')
        f.seek(0x3c)
        pe_offset = struct.unpack('<I', f.read(4))[0]
        if not 64 <= pe_offset < length - 24:
            raise ValueError('Invalid Windows PE header offset')
        f.seek(pe_offset)
        if f.read(4) != b'PE\x00\x00':
            raise ValueError('Invalid Windows PE signature')
        coff = f.read(20)
        sections = struct.unpack_from('<H', coff, 2)[0]
        opt_size = struct.unpack_from('<H', coff, 16)[0]
        if not 1 <= sections <= _MAX_SECTIONS:
            raise ValueError('Unexpected Windows PE section count')
        table_offset = pe_offset + 24 + opt_size
        if table_offset + 40 * sections > length:
            raise ValueError('Truncated Windows PE section table')
        read_any = False
        for i in range(sections):
            f.seek(table_offset + 40 * i)
            hdr = f.read(40)
            name = hdr[:8].split(b'\x00', 1)[0]
            # clang/MinGW/LLD put string constants in .rdata, occasionally .data.
            if not (name in (b'.rdata', b'.data', b'.rodata') or name.startswith((b'.rdata$', b'.data$', b'.rodata$'))):
                continue
            size, offset = struct.unpack_from('<II', hdr, 16)
            if not (0 < size <= _MAX_DATA_SECTION and 0 <= offset <= length - size):
                raise ValueError(f'Invalid {name.decode("ascii")} section size/offset')
            f.seek(offset)
            data = f.read(size)
            if len(data) != size:
                raise ValueError('Truncated section')
            read_any = True
            yield data
        if not read_any:
            raise ValueError('No initialized PE data section was found')


@lru_cache(maxsize=8)
def _compiled_probe(path: str, size: int, stamp: int):
    pending = {name: set(parts) for name, parts in SIGNATURES.items()}
    for blob in _read_cstrings_in_pe_data(Path(path)):
        for parts in pending.values():
            parts.difference_update({part for part in parts if part in blob})
    return {name: not remaining for name, remaining in pending.items()}


@lru_cache(maxsize=8)
def _sha256(path: str, size: int, stamp: int):
    path = Path(path)
    h = hashlib.sha256()
    with path.open('rb') as fh:
        for block in iter(lambda: fh.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def _matches_marker(root: Path, rel: str, sha: str):
    path = root / rel
    try:
        value = path.read_text(encoding='ascii').strip().lower()
        return len(value) == 64 and all(c in '0123456789abcdef' for c in value) and value == sha
    except (OSError, UnicodeError):
        return False


def detect(exe: Path, root: Path):
    """Return {features, evidence, warning}; never trust unrelated old hashes."""
    exe, root = Path(exe), Path(root)
    features = {key: False for key in SIGNATURES}
    evidence = {key: 'not verified' for key in SIGNATURES}
    result = {'features': features, 'evidence': evidence, 'warning': None}
    try:
        stat = exe.stat()
        compiled = _compiled_probe(str(exe.resolve()), stat.st_size, stat.st_mtime_ns)
    except (OSError, ValueError, struct.error) as exc:
        compiled = {key: False for key in SIGNATURES}
        result['warning'] = f'Compiled-feature probe unavailable: {exc}'
    for key, has_evidence in compiled.items():
        if has_evidence:
            features[key] = True
            evidence[key] = 'compiled PE data signatures'

    # Preserve the old exact-match safety guarantees. This never carries an
    # old feature to an unrelated new build merely because it was installed once.
    if exe.is_file() and not all(features.values()):
        try:
            stat = exe.stat()
            digest = _sha256(str(exe.resolve()), stat.st_size, stat.st_mtime_ns)
            matches = {key: _matches_marker(root, marker, digest)
                       for key, marker in _MARKERS.items()}
            for key in features:
                if not features[key] and matches.get(key, False):
                    features[key] = True
                    evidence[key] = 'exact known-good build hash'
            # Historical upgrades were cumulative; require their evidence flag.
            controls = root / 'builds' / 'controls-phase4'
            if matches['smaa'] or (matches['controller_remap'] and (controls / 'smaa.enabled').is_file()):
                features['smaa'] = True
                evidence['smaa'] = 'exact SMAA or cumulative controls build marker'
            if (matches['smaa'] or matches['fxaa'] or
                (matches['controller_remap'] and (controls / 'fxaa.enabled').is_file())):
                features['fxaa'] = True
                evidence['fxaa'] = 'exact cumulative FXAA build marker'
            if ((matches['fxaa'] and (root / 'builds/fxaa-phase2/texture-filter.enabled').is_file()) or
                (matches['smaa'] and (root / 'builds/smaa-phase3/texture-filter.enabled').is_file()) or
                (matches['controller_remap'] and (controls / 'texture-filter.enabled').is_file())):
                features['texture_filters'] = True
                evidence['texture_filters'] = 'exact cumulative texture build marker'
        except (OSError, ValueError):
            pass
    return result


def compiled_signature_details(exe: Path):
    """Diagnose missing strings from compiled PE data, not source comments."""
    seen = {name: set() for name in SIGNATURES}
    for blob in _read_cstrings_in_pe_data(Path(exe)):
        for name, parts in SIGNATURES.items():
            seen[name].update(p for p in parts if p in blob)
    return {name: {'matched': [p.decode('utf-8', 'replace') for p in parts if p in seen[name]],
                   'missing': [p.decode('utf-8', 'replace') for p in parts if p not in seen[name]]}
            for name, parts in SIGNATURES.items()}


def has_feature(exe: Path, root: Path, name: str):
    return bool(detect(exe, root)['features'].get(name, False))


def has_bloom_runtime():
    # Match the current launcher helper's core detection configuration.
    import tls_launcher_core as core
    return has_feature(core.ROOT / "pc-thelaststory" / "build" / "recomp-build" / "wiiboot.exe", core.ROOT, "bloom")
