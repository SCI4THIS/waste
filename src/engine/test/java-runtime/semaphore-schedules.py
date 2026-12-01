#!/usr/bin/env python3
"""Stage semaphore enrollment/lifetime gates and a late-wake negative control.

Production files and installed providers are never instrumented. The positive
variant retains the production algorithm. The negative moves wake past scope
release and the forced last-consumer unmap, and must fail the canonical WAST.
"""
from pathlib import Path
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

REPO=Path(__file__).resolve().parents[4]
INPUTS=REPO/"src/vfs/root/test/system/java-runtime"
SDK=REPO/"src/vfs"
sys.dont_write_bytecode=True
sys.path.insert(0,str(REPO/"src/aux/libc/tools"))
from shared_libc import rewrite,check_imports

GATE=r'''
static void schedule_gate(uint32_t *gate) {
    if(!gate)return;
    __atomic_store_n(gate,1,__ATOMIC_RELEASE);waste_wake_word(gate,1);
    while(!__atomic_load_n(gate+1,__ATOMIC_ACQUIRE))waste_wait_word(gate+1,0,WASTE_WAIT_CLOCK_NONE,0);
}
'''

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir",type=Path,required=True)
    parser.add_argument("--runner",type=Path,default=REPO/"build/cli-rt/wasm")
    parser.add_argument("--run",action="store_true")
    parser.add_argument("--cc",default=os.environ.get("CC") or "clang")
    parser.add_argument("--ld",default=os.environ.get("WASM_LD") or shutil.which("wasm-ld") or str(REPO/"build/engine/toolchain/usr/bin/wasm-ld"))
    args=parser.parse_args();build=args.build_dir.resolve()
    if not build.is_relative_to(REPO/"build") or build==REPO/"build":parser.error("outputs must stay beneath build/")
    build.mkdir(parents=True,exist_ok=True)
    env=os.environ.copy();fallback=REPO/"build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):env["LD_LIBRARY_PATH"]=str(fallback/"lib")+(":"+env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    commands=[]
    def run(label,command,**kwargs):
        result=subprocess.run([str(v) for v in command],cwd=REPO,env=env,text=True,capture_output=True,**kwargs)
        (build/(label+".log")).write_text(result.stdout+result.stderr)
        commands.append(dict(label=label,status=result.returncode))
        return result
    def require(label,command,**kwargs):
        result=run(label,command,**kwargs)
        if result.returncode:raise RuntimeError(label+": "+result.stdout+result.stderr)
        return result
    def replace_once(source,old,new):
        if source.count(old)!=1:raise RuntimeError("missing unique source boundary: "+old)
        return source.replace(old,new,1)
    flags=["--target=wasm32","-O2","-std=c11","-Wall","-Wextra","-Werror","-ffreestanding","-fno-builtin",
           "-fno-stack-protector","-fPIC","-nostdinc","-nostdlib","-isystem",SDK/"usr/include",
           "-isystem",SDK/"usr/lib/waste/cc/include","-matomics","-mbulk-memory","-ftls-model=local-exec","-DWASTE_SHARED_MEMORY_V1"]
    tls=["--export="+name for name in ["__tls_base","__tls_size","__tls_align","__wasm_init_tls"]]
    provider=SDK/"lib/waste/shared-v1/libc.so.wasm"
    report=dict(scope="staged semaphore scheduling gates; production algorithm preserved in positive variant",commands=commands)
    try:
        require("observer-compile",[args.cc,*flags,"-c",INPUTS/"semaphore-schedule.c","-o",build/"observer.o"])
        require("crt-compile",[args.cc,*flags,"-DWASTE_SHARED_LIBC_IMPORTS","-DWASTE_MAIN_TWO_ARGS","-c",REPO/"src/aux/libc/waste-crt.c","-o",build/"crt.o"])
        require("observer-link",[args.ld,"--no-entry","--import-memory","--import-table","--experimental-pic",
            "--unresolved-symbols=import-dynamic","--shared-memory","--max-memory=2147483648","--export=_start","--export=main",
            "--export=__heap_base","--export=__data_end","--export=__stack_pointer","--global-base=327680","--table-base=1024",
            *tls,build/"observer.o",build/"crt.o","-o",build/"observer.raw.wasm"])
        rewrite(build/"observer.raw.wasm",provider,build/"observer.wasm");check_imports([build/"observer.wasm"],provider)
        original=(REPO/"src/aux/libc/semaphore.c").read_text()
        positive=replace_once(original,"int sem_post(sem_t *sem) {",GATE+"\nint sem_post(sem_t *sem) {")
        marker="int sem_post(sem_t *sem) {\n    if(!valid(sem))return failed(EINVAL);\n    repair_after_fork(sem);"
        positive=replace_once(positive,marker,marker+"\n    uint32_t *post_gate=(uint32_t *)(uintptr_t)sem->_reserved[2];")
        positive=replace_once(positive,"    /* SEM_POST_RETURN_BOUNDARY:","    schedule_gate(post_gate);\n    /* SEM_POST_RETURN_BOUNDARY:")
        positive=replace_once(positive,"    /* SEM_WAIT_REGISTERED_BOUNDARY:","    schedule_gate((uint32_t *)(uintptr_t)sem->_reserved[1]);\n    /* SEM_WAIT_REGISTERED_BOUNDARY:")
        wake="            if((state>>32) && waste_wake_word(token_word(sem),1)<0)__builtin_trap();"
        negative=replace_once(positive,wake,"")
        negative=replace_once(negative,"    /* SEM_POST_RETURN_BOUNDARY:",wake+"\n    /* SEM_POST_RETURN_BOUNDARY:")
        objects=sorted((REPO/"build/aux/libc/shared-v1/objects").rglob("*.o"))
        if not any(p.name=="semaphore.o" for p in objects):raise RuntimeError("build shared-v1 libc first")
        objects=[p for p in objects if p.name!="semaphore.o"]+[REPO/"build/aux/libc/shared-v1/llvm-math/math.o"]
        for label,source in [("controlled",positive),("late-wake",negative)]:
            (build/(label+".c")).write_text(source)
            require(label+"-compile",[args.cc,*flags,"-I",REPO/"src/aux/libc","-c",build/(label+".c"),"-o",build/(label+".o")])
            require(label+"-link",[args.ld,"--shared","--import-memory","--import-table","--export-all","--allow-undefined","--no-entry",
                "--shared-memory","--max-memory=4294967296",*tls,*objects,build/(label+".o"),"-o",build/(label+".so.wasm")])
        scenario=dict(fixture="src/vfs/usr/share/waste/launch.wast",assertions=70,exitStatus=0,files=[
            dict(path=path,mode=420,source=str(build/"controlled.so.wasm")) for path in ["/lib/waste/shared-v1/libc.so.wasm","/usr/lib/waste/shared-v1/libc.so.wasm"]])
        scenario["files"] += [dict(path="/tmp/semaphore-schedule.wasm",mode=493,source=str(build/"observer.wasm")),
            dict(path="/tmp/semaphore-schedule.wast",mode=420,source=str(INPUTS/"semaphore-schedule.wast"))]
        scenario["events"]=[dict(after="# ",text="/tmp/semaphore-schedule.wasm > /tmp/semaphore-schedule.bin; printf '%s\\n' \"$?\" > /tmp/semaphore-schedule-status.txt; /bin/wast --verbose /tmp/semaphore-schedule.wast; exit \"$?\"\n")]
        (build/"semaphore-schedule-browser.json").write_text(json.dumps(scenario,indent=2)+"\n")
        if args.run:
            for label in ["controlled","late-wake"]:
                directory=Path(tempfile.mkdtemp(prefix=label+"-run-",dir=build))
                argv=[args.runner,"--vfs-root",SDK,"--timeout-ms","60000","--result-file",directory/"results.json"]
                for file in scenario["files"]:
                    source=file["source"] if "shared-v1/libc" not in file["path"] else build/(label+".so.wasm")
                    argv += ["--stage-file",file["path"],format(file["mode"],"o"),source]
                argv += [SDK/"usr/bin/bash","--norc"]
                script=scenario["events"][0]["text"]
                if label=="late-wake":
                    script=script.replace("/bin/wast --verbose", "printf 'SEM_NEGATIVE_STATUS='; cat /tmp/semaphore-schedule-status.txt; /bin/wast --verbose")
                (directory/"commands.sh").write_text(script)
                result=run(label+"-run",argv,input=script)
                if label=="controlled":
                    if result.returncode or "WAST: 69 PASS, 0 FAIL, 69 total" not in result.stdout:raise RuntimeError("controlled schedule failed: "+result.stdout+result.stderr)
                elif result.returncode!=1 or "WAST: 66 PASS, 3 FAIL, 69 total" not in result.stdout or "SEM_NEGATIVE_STATUS=127\n" not in result.stdout:
                    raise RuntimeError("late-wake negative control was not detected: "+result.stdout+result.stderr)
                report[label]=dict(detected=True,results=str(directory/"results.json"))
        print("Semaphore controlled schedules and late-wake negative-control artifacts:",build)
    except (OSError,ValueError,RuntimeError) as error:
        report["error"]=str(error)
        raise
    finally:
        (build/"report.json").write_text(json.dumps(report,indent=2)+"\n")

if __name__=="__main__":main()
