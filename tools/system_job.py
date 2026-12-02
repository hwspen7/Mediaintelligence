"""Windows process-tree containment for local engineering qualification.

A bootstrap blocks on a pipe until it has been assigned to a Job Object.
All descendants inherit job membership. No breakaway is allowed. Native
decoder workers retain their own tighter isolation and memory limits.
"""
import ctypes as C
from ctypes import wintypes as W
import os
import subprocess
import sys
import time

class BasicLimit(C.Structure):
    _fields_=[("per_process_time",C.c_int64),("per_job_time",C.c_int64),("flags",W.DWORD),
        ("min_ws",C.c_size_t),("max_ws",C.c_size_t),("active_process_limit",W.DWORD),
        ("affinity",C.c_size_t),("priority",W.DWORD),("scheduling",W.DWORD)]
class IO(C.Structure):
    _fields_=[(x,C.c_uint64) for x in ("reads","writes","other","read_bytes","write_bytes","other_bytes")]
class Extended(C.Structure):
    _fields_=[("basic",BasicLimit),("io",IO),("process_memory",C.c_size_t),("job_memory",C.c_size_t),
        ("peak_process_memory",C.c_size_t),("peak_job_memory",C.c_size_t)]
class Accounting(C.Structure):
    _fields_=[("user",C.c_int64),("kernel",C.c_int64),("period_user",C.c_int64),("period_kernel",C.c_int64),
        ("page_faults",W.DWORD),("total_processes",W.DWORD),("active_processes",W.DWORD),("terminated_processes",W.DWORD)]

BOOTSTRAP="import sys,subprocess; sys.exit(subprocess.call(sys.argv[1:]) if sys.stdin.buffer.read(1)==b'G' else 125)"

def run_job(command,log,timeout,memory_bytes=8*1024**3,process_limit=64):
    if os.name!="nt":raise RuntimeError("Windows Job Object required")
    if not (1<=timeout<=604800 and 256*1024**2<=memory_bytes<=64*1024**3 and 2<=process_limit<=256):
        raise ValueError("Invalid job policy")
    k=C.WinDLL("kernel32",use_last_error=True)
    def bind(name,result,args):
        fn=getattr(k,name);fn.restype=result;fn.argtypes=args;return fn
    create=bind("CreateJobObjectW",W.HANDLE,[C.c_void_p,W.LPCWSTR])
    configure=bind("SetInformationJobObject",W.BOOL,[W.HANDLE,C.c_int,C.c_void_p,W.DWORD])
    assign=bind("AssignProcessToJobObject",W.BOOL,[W.HANDLE,W.HANDLE])
    query=bind("QueryInformationJobObject",W.BOOL,[W.HANDLE,C.c_int,C.c_void_p,W.DWORD,C.c_void_p])
    terminate=bind("TerminateJobObject",W.BOOL,[W.HANDLE,W.UINT])
    close=bind("CloseHandle",W.BOOL,[W.HANDLE])
    def check(value):
        if not value:raise C.WinError(C.get_last_error())
    job=create(None,None);check(job);proc=None;assigned=False
    start=time.monotonic()
    try:
        limits=Extended()
        # ACTIVE_PROCESS | JOB_MEMORY | KILL_ON_JOB_CLOSE
        limits.basic.flags=0x8|0x200|0x2000
        limits.basic.active_process_limit=process_limit;limits.job_memory=memory_bytes
        check(configure(job,9,C.byref(limits),C.sizeof(limits)))
        with log.open("xb") as stream:
            proc=subprocess.Popen([sys.executable,"-I","-c",BOOTSTRAP,*map(str,command)],
                stdin=subprocess.PIPE,stdout=stream,stderr=subprocess.STDOUT)
            check(assign(job,int(proc._handle)));assigned=True
            proc.stdin.write(b"G");proc.stdin.close()
            timed_out=False
            try:code=proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                timed_out=True;check(terminate(job,124));code=proc.wait(timeout=30)
            actual=Extended();account=Accounting()
            check(query(job,9,C.byref(actual),C.sizeof(actual),None))
            check(query(job,1,C.byref(account),C.sizeof(account),None))
            initial_active=account.active_processes
            # Process handles can signal before Job Object accounting settles.
            # Require actual zero active processes; never classify survivors
            # as success merely because they can be forcibly terminated.
            cleanup_start=time.monotonic()
            deadline=cleanup_start+1.0
            while account.active_processes and time.monotonic()<deadline:
                time.sleep(.01)
                check(query(job,1,C.byref(account),C.sizeof(account),None))
            orphaned=account.active_processes
            if orphaned:check(terminate(job,125))
            cleanup_seconds=time.monotonic()-cleanup_start
        return {"returncode":code,"timed_out":timed_out,"orphaned_processes":orphaned,
            "initial_active_processes":initial_active,"cleanup_seconds":cleanup_seconds,
            "seconds":time.monotonic()-start,"peak_job_commit_bytes":int(actual.peak_job_memory),
            "peak_process_commit_bytes":int(actual.peak_process_memory),"memory_limit_bytes":memory_bytes,
            "process_limit":process_limit,"total_processes":account.total_processes,"log":str(log)}
    finally:
        if proc is not None and proc.poll() is None:
            if assigned:terminate(job,125)
            else:proc.kill()
            proc.wait(timeout=30)
        close(job)
