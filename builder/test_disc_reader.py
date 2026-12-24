"""Optional integration test against the pinned private disc reader.
Usage: python -B builder/test_disc_reader.py PATH_TO_VERIFIED_KIT
Requires PyCryptodome or cryptography in the test Python. Synthetic data only.
No original game assets or keys are embedded in this test.
"""
import hashlib, json, math, shutil, struct, sys, tempfile, contextlib
from pathlib import Path
from unittest.mock import patch
import game_input as g
import build_helpers as h
from test_game_input import fixture
from build_from_dump import stage_reader,reader_sources

ROOT=Path(__file__).resolve().parent.parent

def cbc(key,iv,data,decrypt=False):
    try:
        from Crypto.Cipher import AES
        cipher=AES.new(key,AES.MODE_CBC,iv)
        return cipher.decrypt(data) if decrypt else cipher.encrypt(data)
    except ImportError:
        from cryptography.hazmat.primitives.ciphers import Cipher,algorithms,modes
        cipher=Cipher(algorithms.AES(key),modes.CBC(iv))
        ctx=cipher.decryptor() if decrypt else cipher.encryptor()
        return ctx.update(data)+ctx.finalize()


def main(kit):
    reader_sources(kit)
    with tempfile.TemporaryDirectory() as temp:
        temp=Path(temp); pkg=temp/'wiikit'; pkg.mkdir()
        shutil.copy2(ROOT/'source/wiikit/__init__.py',pkg/'__init__.py')
        stage_reader(kit,pkg); sys.path.insert(0,str(temp))
        from wiikit import disc
        # Never replace the production AES function: test the actual restored
        # dependency in default and pure modes against an independent fixture.
        test_key=bytes(range(16)); test_iv=bytes(reversed(range(16))); plain=b'fixture block!!!'*4
        cipher=cbc(test_key,test_iv,plain)
        assert disc.aes.cbc_decrypt(test_key,test_iv,cipher)==plain
        assert disc.aes.cbc_decrypt(test_key,test_iv,cipher,pure=True)==plain
        assert callable(disc.rvz.Rvz)
        print('PASS: actual default and pure AES helper; no mocking of CBC')
        original=temp/'original'; digest=fixture(original)
        boot=bytearray((original/'sys/boot.bin').read_bytes()); struct.pack_into('>II',boot,0x420,0x4000//4,0x210000//4)
        (original/'sys/boot.bin').write_bytes(boot)
        payload=bytearray(0x410000); payload[:len(boot)]=boot
        for rel,off in [('sys/bi2.bin',0x440),('sys/apploader.img',0x2440),('sys/main.dol',0x4000),('sys/fst.bin',0x210000),('files/file0000.dat',0x400000)]:
            b=(original/rel).read_bytes(); payload[off:off+len(b)]=b
        payload+=bytes(-len(payload)%disc.PAYLOAD)
        part=0x50000; data_off=0x20000; blocks=len(payload)//disc.PAYLOAD
        raw=bytearray(part+data_off+blocks*disc.CLUSTER); raw[:0x100]=boot[:0x100]
        struct.pack_into('>II',raw,0x40000,1,0x40020//4); struct.pack_into('>II',raw,0x40020,part//4,0)
        struct.pack_into('>I',raw,0x4e000,1)
        key=bytes(range(16)); ticket=bytearray((original/'ticket.bin').read_bytes()); tmd=(original/'tmd.bin').read_bytes()
        iv=ticket[0x1dc:0x1e4]+bytes(8); ticket[0x1bf:0x1cf]=cbc(disc.COMMON_KEYS[0],iv,key)
        raw[part:part+len(ticket)]=ticket; (original/'ticket.bin').write_bytes(ticket)
        struct.pack_into('>II',raw,part+0x2a4,len(tmd),0x400//4); struct.pack_into('>II',raw,part+0x2b8,data_off//4,blocks*disc.CLUSTER//4)
        raw[part+0x400:part+0x400+len(tmd)]=tmd
        for i in range(blocks):
            start=part+data_off+i*disc.CLUSTER; data=payload[i*disc.PAYLOAD:(i+1)*disc.PAYLOAD]
            raw[start+disc.HASH_AREA:start+disc.CLUSTER]=cbc(key,bytes(16),data)
        iso=temp/'test.iso'; iso.write_bytes(raw)
        sec=1<<21; n=disc.WII_SECTORS_DL//(sec//disc.WII_SECTOR); used=math.ceil(len(raw)/sec)
        wb=bytearray((used+1)*sec); wb[:4]=b'WBFS'; struct.pack_into('>I',wb,4,len(wb)//512); wb[8:10]=bytes([9,21]); wb[12]=1
        wb[512:768]=raw[:0x100]; struct.pack_into(f'>{n}H',wb,768,*list(range(1,used+1)),*([0]*(n-used)))
        wb[sec:sec+len(raw)]=raw
        whole=temp/'whole.wbfs'; whole.write_bytes(wb)
        split=temp/'split.wbfs'; cut=sec+100003; split.write_bytes(wb[:cut]); companion=temp/'split.wbf1'; companion.write_bytes(wb[cut:])
        originals={p:h.sha256(p) for p in (iso,whole,split,companion)}
        def inventory(root): return {p.relative_to(root).as_posix():h.sha256(p) for p in root.rglob('*') if p.is_file()}
        with patch.object(h,'DOL_SHA256',digest):
            reference=None
            for kind,p in [('iso',iso),('wbfs',whole),('wbfs',split)]:
                g.image_parts(kind,p); h.precheck_game_image(p,temp)
                out=temp/('extract-'+p.stem); disc.extract(str(p),str(out),log=lambda _:None); g.folder_inventory(out)
                files=inventory(out)
                if reference is None: reference=files; first=out
                else: assert files==reference,'Extracted file hashes differ'
                print('PASS:',p.name,'extraction',len(files),'files')
            staged=temp/'staged'; g.stage_folder(first,staged); assert inventory(staged)==reference
            print('PASS: extracted folder staging matches ISO/WBFS SHA-256 inventory')
            assert all(h.sha256(p)==v for p,v in originals.items())
            print('PASS: original image SHA-256 hashes unchanged')
            companion.unlink()
            try: h.precheck_game_image(split,temp)
            except ValueError as e: assert 'incomplete' in str(e).lower(); print('PASS: missing final WBFS part rejected')
            else: raise AssertionError('Truncated split WBFS accepted')

if __name__=='__main__':
    if len(sys.argv)!=2: raise SystemExit(__doc__)
    main(Path(sys.argv[1]))
