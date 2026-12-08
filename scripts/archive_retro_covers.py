"""Upload the approved PSP, PS Vita and PS1 cover snapshot. Never writes catalog files."""
from __future__ import annotations
import argparse, base64, concurrent.futures, gzip, hashlib, io, json, os, re, time, zipfile
from pathlib import Path
from urllib.parse import quote, urljoin, urlparse
import requests
from PIL import Image
from scripts.archive_backup_batch import owned_metadata, existing_file, public_url
from scripts.archive_item_creation import put_file, verify_remote

TARGETS = {
    "PSP": ("psvitaalive-psp-game-covers", "PSVitaAlive PSP Game Covers"),
    "PS-Vita": ("psvitaalive-ps-vita-game-covers", "PSVitaAlive PS Vita Game Covers"),
    "PS1": ("psvitaalive-ps1-game-covers", "PSVitaAlive PS1 Game Covers"),
}
HOSTS = {
    "raw.githubusercontent.com", "cdn.jsdelivr.net", "apollo2.dl.playstation.net",
    "store.playstation.com", "image.api.playstation.com", "legacy-img.platprices.com",
    "cdn.suruga-ya.jp", "image.yodobashi.com", "psxdatacenter.com", "solarisjapan.com",
    "tshop.r10s.jp", "www.suruga-ya.jp",
}
EXT = {"PNG":"png", "JPEG":"jpg", "WEBP":"webp", "GIF":"gif"}
MAX = 16_000_000
STAGED = {}

def load_staged():
    path = Path("config/retro-cover-source-stash-20261208.json")
    if not path.exists():
        return
    shards = json.loads(path.read_text("utf-8"))
    token = os.environ.get("GITHUB_TOKEN", "").strip()
    if not token or not isinstance(shards,list) or len(shards)>20:
        raise ValueError("Missing read-only GitHub credential for verified source snapshots")
    for shard in shards:
        blob = shard["blob"]
        if not re.fullmatch(r"[0-9a-f]{40}",blob):
            raise ValueError("Invalid source snapshot identifier")
        r = requests.get("https://api.github.com/repos/VegettoSan/PSVitaAlive/git/blobs/"+blob,
             headers={"Authorization":"Bearer "+token,"Accept":"application/vnd.github+json"},timeout=30)
        r.raise_for_status()
        data = base64.b64decode("".join(r.json()["content"].split()),validate=True)
        if len(data) != shard["size"] or len(data) > 900_000 or hashlib.sha256(data).hexdigest() != shard["sha256"]:
            raise ValueError("Source snapshot integrity failed")
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            if len(z.infolist()) != shard["files"]:
                raise ValueError("Source snapshot file count failed")
            for info in z.infolist():
                name = info.filename
                if not re.fullmatch(r"[0-9a-f]{64}",name) or name in STAGED or info.file_size > 900_000:
                    raise ValueError("Unexpected source snapshot member")
                body = z.read(info)
                if hashlib.sha256(body).hexdigest() != name:
                    raise ValueError("Source artwork digest failed")
                STAGED[name] = body


def artwork(url, sha, size):
    with requests.Session() as sess:
        sess.trust_env = False
        for _ in range(5):
            u = urlparse(url)
            if u.scheme != "https" or u.hostname not in HOSTS or u.username or u.password or u.port:
                raise ValueError("Artwork source not permitted")
            with sess.get(url, stream=True, allow_redirects=False, timeout=(10, 22)) as r:
                if r.is_redirect:
                    url = urljoin(url, r.headers.get("Location", ""))
                    continue
                r.raise_for_status()
                data = bytearray()
                for part in r.iter_content(128*1024):
                    data.extend(part)
                    if len(data) > size or len(data) > MAX:
                        raise ValueError("Artwork byte count differs from manifest")
                if len(data) != size or hashlib.sha256(data).hexdigest() != sha:
                    raise ValueError("Artwork bytes differ from approved hash")
                image = Image.open(io.BytesIO(data))
                ext = EXT[image.format]
                image.verify()
                return data, ext
    raise ValueError("Source redirect limit")

def fetch(row):
    if row["sha256"] in STAGED:
        data = STAGED[row["sha256"]]
        if len(data) != row["bytes"]:
            raise ValueError("Staged source size does not match its catalog entry")
        image = Image.open(io.BytesIO(data))
        ext = EXT[image.format]
        image.verify()
        if not row["archive_path"].endswith("." + ext):
            raise ValueError("Staged source format differs from manifest")
        return data
    failure = None
    for u in dict.fromkeys((row["source"],row.get("original",row["source"]))):
        for attempt in range(2):
            try:
                data, ext = artwork(u,row["sha256"],row["bytes"])
                if not row["archive_path"].endswith("." + ext):
                    raise ValueError("File format differs from manifest")
                return data
            except (requests.RequestException, OSError, ValueError, KeyError) as exc:
                failure = exc
                if isinstance(exc, requests.HTTPError) and exc.response.status_code == 429:
                    time.sleep(15)
                elif attempt == 0:
                    time.sleep(1)
    raise RuntimeError(f"Unverified source for {row['title_id']}") from failure

def pack(platform, plan, dest):
    files = {}
    for row in plan["images"]:
        name = row["archive_path"]
        if not re.fullmatch(r"[A-Za-z0-9]{6,18}/(?:[A-Za-z0-9_-]+/)?cover\.(?:png|jpg|webp|gif)",name):
            raise ValueError("Invalid internal image path")
        if not re.fullmatch(r"[0-9a-f]{64}",row["sha256"]) or not 1 <= row["bytes"] <= MAX:
            raise ValueError("Invalid image digest or size")
        before = files.setdefault(name,row)
        if before["sha256"] != row["sha256"]:
            raise ValueError("Two images share a destination")
    if len(files) != plan["verified_files"]:
        raise ValueError("File count differs from plan")
    names = sorted(files)
    def write(z, n, data):
        i = zipfile.ZipInfo(n,(2026,12,8,0,0,0))
        i.external_attr = 0o100644 << 16
        z.writestr(i,data)
    with zipfile.ZipFile(dest,"w",compression=zipfile.ZIP_STORED) as z, concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
        # Bound outstanding downloaded images for predictable runner memory use.
        for i in range(0,len(names),96):
            chunk=names[i:i+96]
            for n,data in zip(chunk,pool.map(fetch,(files[n] for n in chunk))):
                write(z,n,data)
            print(f"{platform}: verified {min(i+96,len(names))}/{len(names)}",flush=True)
        write(z,"manifest.json",json.dumps(plan,ensure_ascii=False,indent=2).encode())
        write(z,"README.txt",b"PSVitaAlive cover preservation. Organized by Title ID. Original artwork belongs to its respective rights holders. No game installers, games or game data included. Source URLs and checksums in manifest.json.\n")
    with zipfile.ZipFile(dest) as z:
        if z.testzip() is not None:
            raise ValueError("ZIP CRC verification failed")
    return files

def metadata(ident):
    r=requests.get(f"https://archive.org/metadata/{ident}",timeout=25)
    r.raise_for_status()
    return r.json()

def public_checks(ident,name,info,rows,creds,folder):
    md=owned_metadata(ident,creds[2])
    verify_remote(ident,name,info,md,folder)
    sorted_paths=sorted(rows)
    probes={sorted_paths[0],sorted_paths[-1],sorted_paths[len(sorted_paths)//2]}
    probes.update(next((n for n in sorted_paths if n.endswith('.'+e)),sorted_paths[0]) for e in ('jpg','png','webp'))
    for path in sorted(probes):
        u=public_url(ident,name)+"/"+quote(path,safe="/")
        response=requests.get(u,timeout=30)
        if response.status_code!=200 or hashlib.sha256(response.content).hexdigest()!=rows[path]["sha256"]:
            raise ValueError(f"Direct image route did not verify for {path}")

def main():
    args=argparse.ArgumentParser()
    args.add_argument("platform",choices=TARGETS)
    opt=args.parse_args()
    platform=opt.platform
    if os.environ.get("GITHUB_REPOSITORY")!="VegettoSan/PSVitaAlive" or os.environ.get("GITHUB_REF")!="refs/heads/main":
        raise SystemExit("Only canonical main can write the three approved Archive items")
    creds=tuple(os.environ.get(k,"").strip() for k in ("IA_ACCESS_KEY","IA_SECRET_KEY","IA_EXPECTED_UPLOADER"))
    if not all(creds):
        raise SystemExit("Archive access and expected owner must be configured")
    ident,title=TARGETS[platform]
    md=metadata(ident)
    if md:
        owned_metadata(ident,creds[2])
    plan=json.loads(gzip.decompress(Path("config/retro-cover-preservation-20261208.json.gz").read_bytes()))[platform]
    folder=Path("cover-preservation-report")
    folder.mkdir(exist_ok=True)
    name=f"PSVitaAlive-{platform}-Game-Covers.zip"
    dest=folder/name
    load_staged()
    rows=pack(platform,plan,dest)
    size=dest.stat().st_size
    with dest.open("rb") as f:sha=hashlib.file_digest(f,"sha256").hexdigest()
    with dest.open("rb") as f:md5=hashlib.file_digest(f,"md5").hexdigest()
    info={"size":size,"sha256":sha,"md5":md5}
    remote=existing_file(md,name) if md else None
    if md and remote is None:
        raise SystemExit("Archive item exists but expected ZIP is not visible; no overwrite or duplicate upload")
    if remote and (str(remote.get("size"))!=str(size) or remote.get("md5","").lower()!=md5):
        raise SystemExit("Archive item already contains different bytes; no overwrite")
    if not remote:
        # Recheck immediately before PUT to avoid racing other clients or replacing a legacy identifier.
        if metadata(ident):
            raise SystemExit("Identifier was claimed after preflight; no upload")
        put_file(ident,name,folder,creds,metadata={"title":title,"mediatype":"image",
            "collection":"opensource_image","subject":f"PSVitaAlive; video game box art; {platform}",
            "description":"Game cover artwork backup for the PSVitaAlive catalog. The archive uses Title ID folders and includes source attribution and checksums. No games, installers or game data are included."})
    for attempt in range(8):
        try:
            public_checks(ident,name,info,rows,creds,folder)
            break
        except Exception:
            if attempt==7:
                raise RuntimeError("Upload sent, but public ZIP/image verification is still incomplete") from None
            time.sleep(12)
    report={"platform":platform,"identifier":ident,"zip":name,"verified_hash":sha,"image_files":len(rows),"catalog_entries":len(plan["images"])}
    (folder/f"{platform}.json").write_text(json.dumps(report,indent=2))
    print(json.dumps(report),flush=True)

if __name__=="__main__":
    main()
