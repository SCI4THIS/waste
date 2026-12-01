#!/usr/bin/env python3
"""Stage controlled condition schedules and a lost-notification negative control.

Only build/ copies receive instrumentation. The positive provider keeps the
production queue algorithm, adding gates outside its mutation scopes. The
negative provider deliberately delays publication until after mutex release.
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

GATES=r'''
static uint32_t *schedule_gate(pthread_cond_t *condition) {
    return (uint32_t *)(uintptr_t)condition->_reserved[0];
}
static void schedule_before_park(uint32_t *gate) {
    if(!gate)return;
    __atomic_store_n(gate,1,__ATOMIC_RELEASE);waste_wake_word(gate,1);
    while(!__atomic_load_n(gate+1,__ATOMIC_ACQUIRE))waste_wait_word(gate+1,0,WASTE_WAIT_CLOCK_NONE,0);
}
static void schedule_before_reacquire(uint32_t *gate) {
    if(!gate)return;
    __atomic_store_n(gate+2,1,__ATOMIC_RELEASE);waste_wake_word(gate+2,1);
}
'''

LATE_PUBLICATION=r'''
    condition_waiter waiter={.state=1,.queued=1};
    int wait_clock=clock_override==-1 ? condition->_clock : clock_override;
    int clock=timeout ? (wait_clock==CLOCK_REALTIME ? WASTE_WAIT_CLOCK_REALTIME : WASTE_WAIT_CLOCK_MONOTONIC) : WASTE_WAIT_CLOCK_NONE;
    condition->_active++;
    status=pthread_mutex_unlock(mutex);
    if(status){condition->_active--;condition_leave(condition);return status;}
    condition_leave(condition);
    schedule_before_park(schedule);
    if(condition_enter(condition))__builtin_trap();
    waiter.previous=(condition_waiter *)(uintptr_t)condition->_tail;
    waiter.queued=1;
    if(waiter.previous)waiter.previous->next=&waiter;
    else condition->_head=(uint32_t)(uintptr_t)&waiter;
    condition->_tail=(uint32_t)(uintptr_t)&waiter;
    condition->_mutex=(uint32_t)(uintptr_t)mutex;
    condition_leave(condition);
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
    cc=args.cc;ld=args.ld
    env=os.environ.copy();fallback=REPO/"build/engine/toolchain/usr"
    if Path(ld).resolve().is_relative_to(fallback):env["LD_LIBRARY_PATH"]=str(fallback/"lib")+(":"+env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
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
    flags=["--target=wasm32","-O2","-std=c11","-Wall","-Wextra","-Werror","-ffreestanding","-fno-builtin",
           "-fno-stack-protector","-fPIC","-nostdinc","-nostdlib","-isystem",SDK/"usr/include",
           "-isystem",SDK/"usr/lib/waste/cc/include","-matomics","-mbulk-memory","-ftls-model=local-exec","-DWASTE_SHARED_MEMORY_V1"]
    provider=SDK/"lib/waste/shared-v1/libc.so.wasm"
    report=dict(scope="controlled schedules over staged instrumented provider; production queue algorithm unchanged in positive variant",commands=commands)
    try:
        require("observer-compile",[cc,*flags,"-c",INPUTS/"condition-schedule.c","-o",build/"observer.o"])
        require("crt-compile",[cc,*flags,"-DWASTE_SHARED_LIBC_IMPORTS","-DWASTE_MAIN_TWO_ARGS","-c",REPO/"src/aux/libc/waste-crt.c","-o",build/"crt.o"])
        require("observer-link",[ld,"--no-entry","--import-memory","--import-table","--experimental-pic",
            "--unresolved-symbols=import-dynamic","--shared-memory","--max-memory=2147483648","--export=_start","--export=main",
            "--export=__heap_base","--export=__data_end","--export=__stack_pointer","--global-base=327680","--table-base=1024",
            *["--export="+name for name in ["__tls_base","__tls_size","__tls_align","__wasm_init_tls"]],
            build/"observer.o",build/"crt.o","-o",build/"observer.raw.wasm"])
        rewrite(build/"observer.raw.wasm",provider,build/"observer.wasm");check_imports([build/"observer.wasm"],provider)
        original=(REPO/"src/aux/libc/condition.c").read_text()
        positive=original.replace("static int wait_condition(",GATES+"\nstatic int wait_condition(",1)
        marker="    condition_waiter waiter={"
        if positive.count(marker)!=1:raise RuntimeError("missing unique waiter publication boundary")
        positive=positive.replace(marker,"    uint32_t *schedule=schedule_gate(condition);\n"+marker)
        marker="    /* CONDITION_PARK_BOUNDARY:"
        if positive.count(marker)!=1:raise RuntimeError("missing unique condition park boundary")
        positive=positive.replace(marker,"    schedule_before_park(schedule);\n"+marker)
        marker="    int acquired=pthread_mutex_lock(mutex);"
        if positive.count(marker)!=1:raise RuntimeError("missing unique reacquisition boundary")
        positive=positive.replace(marker,"    schedule_before_reacquire(schedule);\n"+marker)
        first=positive.index("    condition_waiter waiter={")
        last=positive.index("    /* CONDITION_PARK_BOUNDARY:",first)
        negative=positive[:first]+LATE_PUBLICATION+positive[last:]
        objects=sorted((REPO/"build/aux/libc/shared-v1/objects").rglob("*.o"))
        if not any(p.name=="condition.o" for p in objects):raise RuntimeError("build shared-v1 libc first")
        objects=[p for p in objects if p.name!="condition.o"]+[REPO/"build/aux/libc/shared-v1/llvm-math/math.o"]
        for label,source in [("controlled",positive),("late-publication",negative)]:
            (build/(label+".c")).write_text(source)
            require(label+"-compile",[cc,*flags,"-Wno-unused-function","-I",REPO/"src/aux/libc","-c",build/(label+".c"),"-o",build/(label+".o")])
            require(label+"-link",[ld,"--shared","--import-memory","--import-table","--export-all","--allow-undefined","--no-entry",
                "--shared-memory","--max-memory=4294967296",*["--export="+name for name in ["__tls_base","__tls_size","__tls_align","__wasm_init_tls"]],
                *objects,build/(label+".o"),"-o",build/(label+".so.wasm")])
        scenario=dict(fixture="src/vfs/usr/share/waste/launch.wast",assertions=62,exitStatus=0,files=[
            dict(path=path,mode=420,source=str(build/"controlled.so.wasm")) for path in ["/lib/waste/shared-v1/libc.so.wasm","/usr/lib/waste/shared-v1/libc.so.wasm"]])
        scenario["files"] += [dict(path="/tmp/condition-schedule.wasm",mode=493,source=str(build/"observer.wasm")),
            dict(path="/tmp/condition-schedule.wast",mode=420,source=str(INPUTS/"condition-schedule.wast"))]
        scenario["events"]=[dict(after="# ",text="/tmp/condition-schedule.wasm > /tmp/condition-schedule.bin; printf '%s\\n' \"$?\" > /tmp/condition-schedule-status.txt; /bin/wast --verbose /tmp/condition-schedule.wast; exit \"$?\"\n")]
        (build/"condition-schedule-browser.json").write_text(json.dumps(scenario,indent=2)+"\n")
        if args.run:
            for label in ["controlled","late-publication"]:
                directory=Path(tempfile.mkdtemp(prefix=label+"-run-",dir=build))
                argv=[args.runner,"--vfs-root",SDK,"--timeout-ms","60000","--result-file",directory/"results.json"]
                for file in scenario["files"]:
                    source=file["source"] if "shared-v1/libc" not in file["path"] else build/(label+".so.wasm")
                    argv += ["--stage-file",file["path"],format(file["mode"],"o"),source]
                argv += [SDK/"usr/bin/bash","--norc"]
                script=scenario["events"][0]["text"];(directory/"commands.sh").write_text(script)
                result=run(label+"-run",argv,input=script)
                if label=="controlled":
                    if result.returncode or "WAST: 61 PASS, 0 FAIL, 61 total" not in result.stdout:raise RuntimeError("controlled schedule failed: "+result.stdout+result.stderr)
                elif result.returncode!=1 or "WAST: 55 PASS, 6 FAIL, 61 total" not in result.stdout:
                    raise RuntimeError("late-publication negative control was not detected: "+result.stdout+result.stderr)
                report[label]=dict(detected=True,results=str(directory/"results.json"))
        print("Condition controlled schedule and late-publication negative-control artifacts:",build)
    except (OSError,ValueError,RuntimeError) as error:
        report["error"]=str(error)
        raise
    finally:
        (build/"report.json").write_text(json.dumps(report,indent=2)+"\n")

if __name__=="__main__":main()
