"""Start the verified local CPU model on localhost; no QNX control connection."""
import argparse
import json
from pathlib import Path
import subprocess
import urllib.request


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--background",action="store_true")
    parser.add_argument("--port",type=int,default=18081)
    args=parser.parse_args()
    if not 1<=args.port<=65535:parser.error("invalid port")
    folder=Path(__file__).resolve().parent.parent/"build/local-model"
    if not (folder/"manifest.json").is_file():parser.error("run python host/setup_local_model.py first")
    model=json.loads((folder/"manifest.json").read_text())
    url=f"http://127.0.0.1:{args.port}"
    try:
        with urllib.request.urlopen(url+"/v1/models",timeout=2) as response:
            ids={m["id"] for m in json.load(response).get("data",[])}
        if "irrigation-local" in ids:
            print("Local model already available:",url+"/v1");return
        raise RuntimeError("port is occupied by a different model service")
    except OSError:
        pass
    command=[model["server"],"-m",model["model"],"--host","127.0.0.1","--port",str(args.port),
             "--alias","irrigation-local","-c","4096","-t","4","-ngl","0","--no-webui"]
    with (folder/"server-console.txt").open("wb") as log:
        child=subprocess.Popen(command,stdout=log,stderr=subprocess.STDOUT,
            creationflags=getattr(subprocess,"CREATE_NO_WINDOW",0))
    (folder/"server.pid").write_text(str(child.pid))
    print("Local CPU model starting:",url+"/v1","PID",child.pid,flush=True)
    if not args.background:
        try:child.wait()
        except KeyboardInterrupt:
            child.terminate();child.wait(timeout=5)


if __name__=="__main__":main()
