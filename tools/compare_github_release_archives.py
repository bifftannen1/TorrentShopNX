"""Compare complete public upstream Switch releases by SHA-256.

Input is the audited candidate-pairs JSON, including exact release tags,
GitHub asset IDs, browser download URLs, filenames, byte counts and digests.
No game data or torrent downloads are used.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import zipfile


def hash_stream(stream):
    digest = hashlib.sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        digest.update(block)
    return digest.hexdigest()


def official_download(cache, repo, asset):
    filename = asset["name"]
    if Path(filename).name != filename or "/" in filename or "\\" in filename:
        raise ValueError(f"Unsafe asset filename: {filename}")
    path = cache / f'{asset["id"]}-{filename}'
    prefix = f"https://github.com/{repo}/releases/download/"
    if not asset["url"].lower().startswith(prefix.lower()):
        raise ValueError(f"Unexpected upstream URL: {asset['url']}")
    if not path.exists() or path.stat().st_size != asset["size"]:
        curl = shutil.which("curl.exe") or shutil.which("curl")
        if not curl:
            raise RuntimeError("curl is required")
        process = subprocess.run(
            [curl, "--location", "--fail", "--silent", "--show-error", "--retry", "2",
             "--max-time", "600", "--output", str(path), asset["url"]],
            capture_output=True, check=False,
        )
        if process.returncode or not path.exists() or path.stat().st_size != asset["size"]:
            with path.open("wb") as stream:
                process = subprocess.run(
                    ["gh", "api", "-H", "Accept: application/octet-stream",
                     f'repos/{repo}/releases/assets/{asset["id"]}'],
                    stdout=stream, stderr=subprocess.PIPE, timeout=600, check=False,
                )
            if process.returncode or path.stat().st_size != asset["size"]:
                raise RuntimeError(f"Cannot download verified-size asset: {asset['url']}")
    with path.open("rb") as stream:
        actual = hash_stream(stream)
    published = asset.get("digest")
    if published and published != "sha256:" + actual:
        raise RuntimeError(f"Published digest mismatch: {asset['url']}")
    return path, actual


def archive_files(path, asset, digest):
    name = asset["name"]
    if name.lower().endswith(".nro"):
        with path.open("rb") as stream:
            if stream.read(32)[16:20] != b"NRO0":
                raise ValueError(f"Invalid NRO header: {name}")
        return {name: {"size": asset["size"], "sha256": digest}}
    if name.lower().endswith(".zip"):
        result = {}
        with zipfile.ZipFile(path) as archive:
            for info in archive.infolist():
                if info.is_dir():
                    continue
                if info.filename in result:
                    raise ValueError(f"Duplicate ZIP entry: {info.filename}")
                with archive.open(info) as member:
                    result[info.filename] = {"size": info.file_size, "sha256": hash_stream(member)}
        return result
    if name.lower().endswith(".7z"):
        sevenzip = shutil.which("7z") or shutil.which("7zz") or shutil.which("7z.exe")
        if not sevenzip:
            raise RuntimeError("7-Zip is required for 7z archive comparison")
        listing = subprocess.run([sevenzip, "l", "-slt", str(path)], capture_output=True, check=True, text=True)
        members = []
        for record in listing.stdout.split("----------", 1)[-1].split("\n\n"):
            fields = dict(line.split(" = ", 1) for line in record.splitlines() if " = " in line)
            if fields.get("Path") and fields.get("Folder") != "+" and "Size" in fields:
                members.append((fields["Path"], int(fields["Size"])))
        result = {}
        for member, size in members:
            if member in result:
                raise ValueError(f"Duplicate 7z member: {member}")
            with subprocess.Popen([sevenzip, "x", "-so", "-spd", str(path), member], stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL) as process:
                hashed = hash_stream(process.stdout)
                if process.wait():
                    raise RuntimeError(f"Cannot extract 7z member: {member}")
            result[member] = {"size": size, "sha256": hashed}
        if not result:
            raise RuntimeError(f"No files listed in 7z archive: {name}")
        return result
    raise ValueError(f"Unsupported archive format: {name}")


def compare(cache, entry, candidate):
    old, new = candidate["old_assets"][0], candidate["new_assets"][0]
    result = {
        "topic_id": entry["topic_id"], "repo": candidate["repo"],
        "old_tag": candidate["old_tags"][0], "new_tag": candidate["latest_tag"],
        "old_asset": old["name"], "new_asset": new["name"],
    }
    try:
        old_path, old_hash = official_download(cache, candidate["repo"], old)
        new_path, new_hash = official_download(cache, candidate["repo"], new)
        a = archive_files(old_path, old, old_hash)
        b = archive_files(new_path, new, new_hash)
        result.update(
            status="verified_archives", old_archive_sha256=old_hash, new_archive_sha256=new_hash,
            old_hash_origin="github_published" if old.get("digest") else "measured_official_download",
            new_hash_origin="github_published" if new.get("digest") else "measured_official_download",
            old_files=a, new_files=b, changed=sorted(k for k in a.keys() & b.keys() if a[k] != b[k]),
            added=sorted(b.keys() - a.keys()), removed=sorted(a.keys() - b.keys()),
            old_other_assets=[asset for asset in candidate["old_release_assets"] if asset != old],
            new_other_assets=[asset for asset in candidate["new_release_assets"] if asset != new],
        )
    except Exception as error:
        result.update(status="archive_verification_failed", error=str(error))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pairs", type=Path, required=True)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--repo")
    args = parser.parse_args()
    args.cache.mkdir(parents=True, exist_ok=True)
    data = json.loads(args.pairs.read_text(encoding="utf-8"))
    pairs = [(entry, candidate) for entry in data for candidate in entry["candidates"]
             if candidate["status"] == "pair_selected" and (not args.repo or candidate["repo"] == args.repo)]
    with args.results.open("a", encoding="utf-8") as output:
        # Keep a shared release asset from being downloaded twice concurrently.
        # Each pair is bounded by the actual sizes published by the releases API.
        for entry, candidate in pairs:
            result = compare(args.cache, entry, candidate)
            output.write(json.dumps(result, ensure_ascii=False) + "\n")
            output.flush()
            print(result["topic_id"], result["repo"], result["status"], flush=True)


if __name__ == "__main__":
    main()
