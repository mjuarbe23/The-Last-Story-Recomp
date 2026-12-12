"""Compile the actual shader pair captured from the second New Game failure.
Run before launch using the same existing SDK executable; no installs/downloads.
"""
from pathlib import Path
import argparse
import tempfile,subprocess
from compile_spirv import compiler,words

def main():
    parser=argparse.ArgumentParser(description='Optional local New Game shader regression; captured inputs are not redistributed.')
    parser.add_argument('--source-dir',type=Path,required=True,help='Directory holding locally retained new_game_second.vert and .frag')
    args=parser.parse_args()
    exe=compiler()
    if not exe: raise SystemExit('Existing Vulkan SDK compiler not found')
    val=exe.with_name('spirv-val.exe' if exe.suffix.lower()=='.exe' else 'spirv-val')
    if not val.is_file(): raise SystemExit('Existing SDK SPIR-V validator required')
    sources=args.source_dir.resolve(strict=True)
    if not all((sources/f'new_game_second.{stage}').is_file() for stage in ('vert','frag')):
        raise SystemExit('Local captured shader inputs missing; no compilation attempted.')
    with tempfile.TemporaryDirectory() as tmp:
        for stage in ('vert','frag'):
            target=Path(tmp)/f'new-game.{stage}.spv'
            src=sources/f'new_game_second.{stage}'
            subprocess.run([str(exe),'-V','--target-env','vulkan1.0','-S',stage,'-o',str(target),str(src)],check=True,timeout=35)
            words(target.read_bytes())
            subprocess.run([str(val),'--target-env','vulkan1.0',str(target)],check=True,timeout=30)
    print('PASS: the actual previously missing New Game shader pair compiles on this PC.')
if __name__=='__main__': main()
