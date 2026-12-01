#!/usr/bin/env python3
"""Stage pinned libffi type definitions and a private WASTE scalar header profile."""
from pathlib import Path
import argparse
import re
import sys

PACKAGE=Path(__file__).resolve().parent
sys.dont_write_bytecode=True
sys.path.insert(0,str(PACKAGE.parent))
import prepare as java_prepare


def write_changed(path,text):
    if not path.is_file() or path.read_text()!=text:path.write_text(text)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir",type=Path,required=True)
    args=parser.parse_args();build=java_prepare.output_path(args.build_dir)
    pins=java_prepare.sources();java_prepare.stage_one(pins["libffi"],build/"source")
    include=build/"include";include.mkdir(parents=True,exist_ok=True)
    version=re.search(r'AC_INIT\(\[libffi\],\[([^\]]+)\]',(build/"source/configure.ac").read_text())[1]
    major,minor,patch=[int(value) for value in version.split(".")]
    replacements={"TARGET":"WASTE_WASM32","VERSION":version,"FFI_VERSION_STRING":version,
                  "FFI_VERSION_NUMBER":str(major*10000+minor*100+patch),"HAVE_LONG_DOUBLE":"1","FFI_EXEC_TRAMPOLINE_TABLE":"0"}
    header=(build/"source/include/ffi.h.in").read_text()
    for name,value in replacements.items():header=header.replace("@"+name+"@",value)
    if re.search(r'@[A-Za-z_0-9]+@',header):raise ValueError("unresolved libffi header template")
    write_changed(include/"ffi.h",header)
    for name in ["ffi_common.h"]:write_changed(include/name,(build/"source/include"/name).read_text())
    for name in ["ffitarget.h","fficonfig.h"]:write_changed(include/name,(PACKAGE/name).read_text())
    types=(build/"source/src/types.c").read_text()
    needle="  return sizeof(ffi_closure);"
    if types.count(needle)!=1:raise ValueError("libffi closure-size query changed; review scalar-profile adaptation")
    types=types.replace(needle,"#if FFI_CLOSURES\n  return sizeof(ffi_closure);\n#else\n  return 0;\n#endif")
    write_changed(build/"types.c",types)
    write_changed(build/"LICENSE",(build/"source/LICENSE").read_text())


if __name__=="__main__":main()
