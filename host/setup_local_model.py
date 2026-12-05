"""Install a small CPU-only model/runtime inside ignored build/ (no API key)."""
import argparse
import hashlib
import json
from pathlib import Path
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent.parent / "build/local-model"
RELEASE = "b13004"
MODELS = {
    "smollm2": ("HuggingFaceTB/SmolLM2-360M-Instruct-GGUF", "smollm2-360m-instruct-q8_0.gguf",
                "48ab3034d0dd401fbc721eb1df3217902fee7dab9078992d66431f09b7750201"),
    "qwen3": ("Qwen/Qwen3-0.6B-GGUF", "Qwen3-0.6B-Q8_0.gguf",
              "9465e63a22add5354d9bb4b99e90117043c7124007664907259bd16d043bb031"),
}


def metadata(url):
    request = urllib.request.Request(url, headers={"User-Agent": "qnx-irrigation-dev"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.load(response)


def download(url, path, expected):
    if path.is_file() and hashlib.file_digest(path.open("rb"), "sha256").hexdigest() == expected:
        print(path.name, "already verified", flush=True)
        return
    part = path.with_suffix(path.suffix + ".part")
    request = urllib.request.Request(url, headers={"User-Agent": "qnx-irrigation-dev"})
    digest, size, next_report = hashlib.sha256(), 0, 25_000_000
    with urllib.request.urlopen(request, timeout=45) as response, part.open("wb") as output:
        while chunk := response.read(1024 * 1024):
            output.write(chunk)
            digest.update(chunk)
            size += len(chunk)
            if size >= next_report:
                print(path.name, size // 1_000_000, "MB downloaded", flush=True)
                next_report += 25_000_000
    if digest.hexdigest() != expected:
        raise ValueError("Download SHA-256 mismatch: " + path.name)
    part.replace(path)
    print(path.name, "SHA-256 verified", flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model",choices=MODELS,default="qwen3")
    args=parser.parse_args()
    model_repo,model_file,model_sha256=MODELS[args.model]
    ROOT.mkdir(parents=True, exist_ok=True)
    release = metadata(f"https://api.github.com/repos/ggml-org/llama.cpp/releases/tags/{RELEASE}")
    asset, = [a for a in release["assets"] if a["name"].endswith("-bin-win-cpu-x64.zip")]
    digest = asset.get("digest", "")
    if not digest.startswith("sha256:"):
        raise ValueError("Official runtime asset has no SHA-256 metadata")
    archive = ROOT / asset["name"]
    download(asset["browser_download_url"], archive, digest.removeprefix("sha256:"))
    runtime = ROOT / "runtime"
    runtime.mkdir(exist_ok=True)
    with zipfile.ZipFile(archive) as z:
        for item in z.infolist():
            if not (runtime / item.filename).resolve().is_relative_to(runtime.resolve()):
                raise ValueError("Unsafe runtime archive path")
        for item in z.infolist():
            target=runtime/item.filename
            if item.is_dir():
                target.mkdir(parents=True,exist_ok=True)
                continue
            data=z.read(item)
            # Windows locks DLLs loaded by an existing model process. Leave
            # byte-identical verified runtime files intact when switching models.
            if target.is_file() and hashlib.sha256(target.read_bytes()).digest()==hashlib.sha256(data).digest():
                continue
            target.parent.mkdir(parents=True,exist_ok=True)
            target.write_bytes(data)
    model = metadata(f"https://huggingface.co/api/models/{model_repo}?blobs=true")
    blob, = [s for s in model["siblings"] if s["rfilename"] == model_file]
    if blob["lfs"]["sha256"] != model_sha256:
        raise ValueError("Official model content differs from the pinned SHA-256")
    model_url = f"https://huggingface.co/{model_repo}/resolve/{model['sha']}/{model_file}"
    download(model_url, ROOT / model_file, model_sha256)
    server, = runtime.rglob("llama-server.exe")
    manifest = {"runtime_release": RELEASE, "runtime_url": asset["browser_download_url"],
                "runtime_sha256": digest.removeprefix("sha256:"), "server": str(server.resolve()),
                "model_repo": model_repo, "model_revision": model["sha"], "model_url": model_url,
                "model_sha256": model_sha256, "model": str((ROOT / model_file).resolve())}
    (ROOT / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print("Local CPU model ready:", ROOT / "manifest.json", flush=True)


if __name__ == "__main__":
    main()
