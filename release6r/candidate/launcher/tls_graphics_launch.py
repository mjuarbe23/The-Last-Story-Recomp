"""Shared launcher policy; never promotes an executable or writes game data.

A future validation step must create a hash-bound release receipt. This module
contains no receipt creator and this development checkpoint contains no receipt.
"""
from __future__ import annotations
import hashlib
import json
import math
from dataclasses import dataclass
from pathlib import Path

APIS = ('OpenGL', 'Vulkan')  # DX12 remains reserved, not a selectable implementation.
VULKAN_GATES = ('SCALE', 'MSAA', 'UTILITY', 'BLOOM', 'DOF', 'SSAO', 'SHADOW_GPU')
REQUIRED_GATES = ('sdk_build', 'thp_binary', 'opengl_regression', 'vulkan_enhancements', 'gameplay', 'save_compatibility', 'performance')

@dataclass(frozen=True)
class Runtime:
    api: str
    executable: Path
    working_directory: Path
    compiler: Path | None = None
    nand: Path | None = None
    shader_list: Path | None = None


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for b in iter(lambda: f.read(1024 * 1024), b''):
            h.update(b)
    return h.hexdigest()


def checked_file(path: Path, expected: str, description: str) -> Path:
    if not path.is_file() or not isinstance(expected, str) or len(expected) != 64 or sha256(path) != expected.lower():
        raise ValueError(f'{description} missing or different from the validated receipt. Game not launched.')
    return path


def resolve_runtime(project: Path, api: str) -> Runtime:
    if api not in APIS:
        raise ValueError('Unknown or unimplemented graphics API.')
    if (project.parent / 'DEVELOPMENT-HOLD.txt').exists():
        raise ValueError('Staged launcher is incomplete or on development hold; game not launched.')
    build = project / 'build'
    legacy = build / 'recomp-build' / 'wiiboot.exe'
    root = build / 'unified-graphics'
    receipt = root / 'Validated-Release.json'
    # Early main integration deliberately keeps the original GL binary and NAND.
    early = build / 'unified-graphics-r2'
    marker = early / 'Early-Integration.json'
    if marker.is_file():
        if api == 'OpenGL':
            if not legacy.is_file():
                raise ValueError('Original OpenGL executable missing.')
            return Runtime(api, legacy, build / 'run1')
        try:
            d = json.loads(marker.read_text(encoding='utf-8'))
            if (d.get('schema') != 1 or d.get('status') != 'early-main-integration' or
                Path(d['project']).resolve() != project.resolve() or
                d.get('checks') != {'sdk_build': True, 'thp_binary': True} or
                d.get('release_validated') is not False):
                raise ValueError('Invalid early integration receipt.')
            exe = checked_file(early / 'wiiboot.exe', d.get('exe_sha256'), 'R2 executable')
            checked_file(early / 'SDL3.dll', d.get('sdl_sha256'), 'R2 SDL3 runtime')
            compiler = Path(d['compiler'])
            if not compiler.is_absolute() or compiler.name.lower() != 'glslangvalidator.exe':
                raise ValueError('Invalid local shader compiler.')
            checked_file(compiler, d.get('compiler_sha256'), 'Local shader compiler')
            for folder in (early / 'nand', early / 'run-vulkan'):
                if not folder.is_dir():
                    raise ValueError('Separate Vulkan data folder missing.')
            return Runtime(api, exe, early / 'run-vulkan', compiler, early / 'nand', early / 'shaderlist.txt')
        except (OSError, TypeError, KeyError, ValueError) as exc:
            raise ValueError(f'Early Vulkan integration rejected: {exc}') from exc
    # A separate test tree may carry an explicitly non-release receipt. It
    # cannot enable Vulkan in a normal installation.
    preview = project.parent / 'ISOLATED-LAUNCHER-TEST.json'
    if preview.is_file():
        try:
            p = json.loads(preview.read_text(encoding='utf-8'))
            if p.get('schema') != 1 or p.get('status') != 'isolated-test' or Path(p['root']).resolve() != project.parent.resolve():
                raise ValueError('Invalid isolated launcher marker.')
            test_receipt = root / 'Build-Test-Receipt.json'
            d = json.loads(test_receipt.read_text(encoding='utf-8'))
            if d.get('schema') != 1 or d.get('status') != 'build-tested-only' or d.get('checks') != {'sdk_build': True, 'thp_binary': True}:
                raise ValueError('Isolated build receipt incomplete.')
            exe = checked_file(root / 'wiiboot.exe', d.get('exe_sha256'), 'Isolated unified executable')
            checked_file(root / 'SDL3.dll', d.get('sdl_sha256'), 'Isolated SDL3 runtime')
            compiler = None
            if api == 'Vulkan':
                compiler = Path(d['compiler'])
                if not compiler.is_absolute() or compiler.name.lower() != 'glslangvalidator.exe':
                    raise ValueError('Invalid isolated shader compiler.')
                checked_file(compiler, d.get('compiler_sha256'), 'Local shader compiler')
            return Runtime(api, exe, build / ('run-vulkan' if api == 'Vulkan' else 'run1'), compiler)
        except (OSError, TypeError, KeyError, ValueError) as exc:
            raise ValueError(f'Isolated test receipt rejected: {exc}') from exc
    if not receipt.exists():
        if api == 'OpenGL':
            if not legacy.is_file():
                raise ValueError('Original OpenGL executable missing.')
            return Runtime(api, legacy, build / 'run1')
        raise ValueError('Vulkan has not passed the cumulative release gates. The original OpenGL build is still available.')
    try:
        data = json.loads(receipt.read_text(encoding='utf-8'))
        if (not isinstance(data, dict) or data.get('schema') != 1 or
            data.get('status') != 'validated' or data.get('apis') != list(APIS) or
            not isinstance(data.get('checks'), dict) or
            not all(data['checks'].get(key) is True for key in REQUIRED_GATES)):
            raise ValueError('Incomplete unified graphics validation receipt.')
        exe = checked_file(root / 'wiiboot.exe', data.get('exe_sha256'), 'Unified executable')
        checked_file(root / 'SDL3.dll', data.get('sdl_sha256'), 'Unified SDL3 runtime')
        compiler = None
        if api == 'Vulkan':
            compiler = Path(data['compiler'])
            if not compiler.is_absolute() or compiler.name.lower() != 'glslangvalidator.exe':
                raise ValueError('Invalid Vulkan compiler location.')
            checked_file(compiler, data.get('compiler_sha256'), 'Local shader compiler')
        return Runtime(api, exe, build / ('run-vulkan' if api == 'Vulkan' else 'run1'), compiler)
    except (OSError, TypeError, KeyError, ValueError) as exc:
        # An invalid promotion never silently substitutes another API or binary.
        raise ValueError(f'Unified graphics receipt rejected: {exc}') from exc


def validate_presentation(api: str, settings: dict) -> None:
    if api not in APIS:
        raise ValueError('Unknown graphics API.')
    aa = settings['antialiasing']
    if aa not in ('Off', 'FXAA', 'SMAA 1x High'):
        raise ValueError('Unknown post-process AA.')
    if api == 'OpenGL' and aa != 'Off':
        # Preserve the established enhanced-presentation requirement exactly.
        raise ValueError('OpenGL enhanced presentation requires Post-process AA Off; use Hardware MSAA.')
    if aa != 'Off' and (settings['cas_enabled'] or settings['fsr1_mode'] != 'Off'):
        raise ValueError('FXAA/SMAA and CAS/FSR are alternate presentation paths. Select one; settings will not be silently ignored.')


def apply_backend_environment(env: dict, runtime: Runtime) -> None:
    # Do not inherit old diagnostic bridges or experimental Vulkan overrides.
    for key in list(env):
        if key.upper().startswith('TLS_VK_') or key.upper() in ('TLS_GRAPHICS_API','WIIKIT_SHADERSALT'):
            del env[key]
    env['TLS_GRAPHICS_API'] = runtime.api.lower()
    env['TLS_SELF_SHADOW_THP_GUARD'] = '1'
    if runtime.api == 'Vulkan':
        if runtime.compiler is None:
            raise ValueError('Vulkan requires the validated local runtime shader compiler.')
        for name in VULKAN_GATES:
            env['TLS_VK_DEV_' + name] = '1'
        env['TLS_VK_GLSLANG'] = str(runtime.compiler)


def auto_scale(window: str, aspect: str) -> int:
    # Same integer choice as legacy GL, using configured window dimensions.
    # Native fullscreen/high-DPI drawable-size parity still needs validation.
    w, h = map(int, window.split('x'))
    ratio = {'16:9':16/9, '4:3':4/3}[aspect]
    return max(1, min(4, math.ceil(min(h, w / ratio) / 480 - .01)))


def route_command(args: list[str], settings: dict, runtime: Runtime) -> list[str]:
    result = list(args)
    result[0] = str(runtime.executable)
    if runtime.nand is not None:
        if result.count('--nand') != 1:
            raise ValueError('Expected one NAND argument.')
        result[result.index('--nand') + 1] = str(runtime.nand)
    if runtime.shader_list is not None and '--shader-list' in result:
        if result.count('--shader-list') != 1 or not runtime.shader_list.is_file():
            raise ValueError('Separate Vulkan shader list missing or ambiguous.')
        result[result.index('--shader-list') + 1] = str(runtime.shader_list)
    if runtime.api == 'Vulkan' and settings['scale'] == 'Auto':
        result.extend(['--scale', str(auto_scale(settings['resolution'], settings['aspect']))])
    return result


def apply_validation_diagnostics(env: dict, runtime: Runtime, log_directory: Path) -> None:
    """Separate GX diagnostics for an explicitly isolated Vulkan preview.

    No changes to rendering state, timing, or the original OpenGL launch.
    """
    if runtime.api != 'Vulkan':
        return
    log_directory.mkdir(parents=True, exist_ok=False)
    env['TLS_VK_LIVE_LOG'] = str(log_directory / 'Vulkan_Native.log')
    env['TLS_VK_MISSING_SHADER_LOG'] = str(log_directory / 'Vulkan_Unknown_GX_Shader_Registers.txt')
