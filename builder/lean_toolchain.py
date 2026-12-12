"""Deterministic x64-only subset of the pinned private offline kit.
Keep complete Windows x64 headers, libraries, tool wrappers, and Python.
"""
import json, hashlib
from pathlib import PurePosixPath

OTHER_TARGETS=('aarch64','arm64ec','armv7','i686')
PREFIX='offline/clang64/'

def keep(rel):
    if not rel.startswith(PREFIX): return True
    tail=rel[len(PREFIX):]; parts=PurePosixPath(tail).parts
    name=parts[-1].lower()
    # Retain license/notice texts even in a removed subtree.
    if any(x in name for x in ('license','copyright','notice','copying')): return True
    if parts[0].startswith(tuple(t+'-' for t in OTHER_TARGETS)): return False
    if parts[0]=='bin':
        if name.startswith(tuple(t+'-' for t in OTHER_TARGETS)): return False
        if name.startswith('x86_64-w64-mingw32uwp-'): return False
        if name in ('cmake.exe','ninja.exe','ccache.exe','clangd.exe','clang-tidy.exe','clang-format.exe','liblldb.dll','git-clang-format','run-clang-tidy','analyze-build','intercept-build','scan-build-py'): return False
        if name.startswith('lldb'): return False
    if len(parts)>1 and parts[:2]==('share','cmake-3.31'): return False
    if len(parts)>4 and parts[:2]==('lib','clang') and parts[3:5]==('lib','linux'): return False
    if len(parts)>5 and parts[:2]==('lib','clang') and parts[3:5]==('lib','windows') and any(name.endswith('-'+t+'.a') or name.endswith('-'+t+'.dll.a') for t in ('aarch64','arm','i386')): return False
    # The compiler's own Python is only used by auxiliary developer tools,
    # not the pinned offline/python used by setup and the recompiler.
    if parts[0]=='python': return False
    return True

def subset(files): return {rel:digest for rel,digest in files.items() if keep(rel)}

def manifest_bytes(files):
    return (json.dumps({'format':'TLS-OFFLINE-TOOLS-X64-1','files':subset(files)},sort_keys=True,indent=2)+'\n').encode('utf-8')

def digest(data): return hashlib.sha256(data).hexdigest()

# Candidate profile: the actual build invokes Python, CMake/Ninja and native
# Windows Clang wrappers; it does not invoke the Unix applets or GNU Make.
def candidate_subset(files):
    return {rel: h for rel,h in subset(files).items() if not (
        rel == PREFIX + '.psxrecomp-bin' or
        rel == PREFIX + 'bin/mingw32-make.exe' or
        rel.startswith(PREFIX + 'busybox/bin/'))}

def candidate_manifest_bytes(files):
    return (json.dumps({'format':'TLS-OFFLINE-TOOLS-X64-REVIEW-1','files':candidate_subset(files)},sort_keys=True,indent=2)+'\n').encode('utf-8')

def candidate_resources(files):
    # Exclude game-derived cover artwork. Retain controller photos privately
    # pending source/license verification; original icon is in launcher source.
    return {r:h for r,h in files.items() if not (r.startswith('payload/launcher/assets/') and not r.startswith('payload/launcher/assets/controllers/'))}

# Folder-only public candidate: no disc-reader crypto dependencies.
def folder_subset(files):
    return {r:h for r,h in candidate_subset(files).items() if not r.startswith('offline/python/Lib/site-packages/Crypto/')}

def folder_manifest_bytes(files):
    return (json.dumps({'format':'TLS-OFFLINE-TOOLS-X64-FOLDER-1','files':folder_subset(files)},sort_keys=True,indent=2)+'\n').encode('utf-8')
