"""Build a private copy of the repository's benchmark worker with a selectable CPU thread count.
Run from the checkout. The CLI, encoder and decoder sources are left untouched.
"""
import os
from pathlib import Path
import subprocess
import tempfile
root=Path.cwd()
script=root/"scripts/macos/build-studio.sh"
source=root/"scripts/benchmarks/image.mm"
output=Path(__file__).resolve().parent.parent/"build/integrated/cpu-trials"
output.mkdir(exist_ok=True,parents=True)
env=dict(os.environ,SHC_BACKEND="cpu",MICA_BINDIR=str(output))
with tempfile.TemporaryDirectory() as td:
    worker=Path(td)/"image.mm"
    key="static mica::gsc::Codec codec;"
    src=source.read_text()
    assert src.count(key)==1
    src=src.replace(key, 'static mica::gsc::Codec codec(mica::gsc::Backend::cpu, unsigned(std::stoul(std::getenv("MICA_BENCH_JOBS"))));')
    worker.write_text('#include <cstdlib>\n'+src)
    body=script.read_text()
    assert body.count("./scripts/benchmarks/image.mm")==1
    body=body.replace("./scripts/benchmarks/image.mm", '-I"$PWD/scripts/benchmarks" "$TRIAL_WORKER"')
    subprocess.run(["/bin/bash","-c",body,script,"--benchmark"],env=dict(env,TRIAL_WORKER=str(worker)),check=True)
subprocess.run(["otool","-L",output/"mica-bench"],check=True)
