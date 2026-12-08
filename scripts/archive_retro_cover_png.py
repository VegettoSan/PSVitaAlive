"""Add the PS Vita client-compatible version of one already published original."""
import hashlib, io, json, os, time, zipfile
from pathlib import Path
import requests
from PIL import Image
from scripts.archive_backup_batch import owned_metadata, existing_file, public_url
from scripts.archive_item_creation import put_file, verify_remote

IDENTIFIER = "psvitaalive-ps-vita-game-covers"
ORIGINAL = "PSVitaAlive-PS-Vita-Game-Covers.zip"
COMPAT = "PSVitaAlive-PS-Vita-Client-Covers.zip"
SOURCE_PATH = "PCSE00965/cover.webp"
TARGET_PATH = "PCSE00965/cover.png"
SOURCE_SHA256 = "f4b6ef6396024145a7cd0bdcf89b23c92491bc778d2fedd6fc7b111e8b1e4a0f"

def main():
    creds=tuple(os.environ.get(k,"").strip() for k in ("IA_ACCESS_KEY","IA_SECRET_KEY","IA_EXPECTED_UPLOADER"))
    if (os.environ.get("GITHUB_REPOSITORY")!="VegettoSan/PSVitaAlive"
        or os.environ.get("GITHUB_REF")!="refs/heads/main" or not all(creds)):
        raise SystemExit("Canonical main and Archive credentials required")
    md=owned_metadata(IDENTIFIER,creds[2])
    source=public_url(IDENTIFIER,ORIGINAL)+"/"+SOURCE_PATH
    r=requests.get(source,timeout=30)
    r.raise_for_status()
    if len(r.content)!=82432 or hashlib.sha256(r.content).hexdigest()!=SOURCE_SHA256:
        raise ValueError("Original WebP does not match the published source")
    im=Image.open(io.BytesIO(r.content))
    if im.format!="WEBP" or im.size!=(640,640):
        raise ValueError("Unexpected original format")
    pixels=im.convert("RGBA")
    f=io.BytesIO(); pixels.save(f,format="PNG")
    body=f.getvalue()
    png=Image.open(io.BytesIO(body)); assert png.tobytes()==pixels.tobytes()
    image_sha=hashlib.sha256(body).hexdigest()
    folder=Path("cover-preservation-report");folder.mkdir(exist_ok=True)
    path=folder/COMPAT
    report={"catalog_id":"killallzombies-3-63","title_id":"PCSE00965","source":source,
        "source_sha256":SOURCE_SHA256,"archive_path":TARGET_PATH,"sha256":image_sha,
        "url":public_url(IDENTIFIER,COMPAT)+"/"+TARGET_PATH,"conversion":"lossless pixel-preserving PNG"}
    with zipfile.ZipFile(path,"w",compression=zipfile.ZIP_STORED) as z:
        z.writestr(zipfile.ZipInfo(TARGET_PATH,(2026,12,8,0,0,0)),body)
        z.writestr(zipfile.ZipInfo("manifest.json",(2026,12,8,0,0,0)),json.dumps(report))
    b=path.read_bytes()
    info={"size":len(b),"sha256":hashlib.sha256(b).hexdigest(),"md5":hashlib.md5(b).hexdigest()}
    if existing_file(md,COMPAT) is None:
        put_file(IDENTIFIER,COMPAT,folder,creds)
    for attempt in range(9):
        try:
            verify_remote(IDENTIFIER,COMPAT,info,owned_metadata(IDENTIFIER,creds[2]),folder)
            q=requests.get(report["url"],timeout=30)
            if q.status_code!=200 or hashlib.sha256(q.content).hexdigest()!=image_sha:
                raise ValueError("PNG route still unavailable or differs")
            break
        except Exception:
            if attempt==8:
                raise
            time.sleep(8)
    (folder/"PS-Vita-client-png.json").write_text(json.dumps(report)+"\n")
    print(json.dumps(report),flush=True)

if __name__=="__main__":
    main()
