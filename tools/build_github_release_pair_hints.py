"""Build exact release hints from completed archive comparisons.

An upstream SHA-256 or a locally measured official download hash is necessary.
Identity and file ownership are still verified on the Switch before applying.
"""
import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pairs", type=Path, required=True)
    parser.add_argument("--manifests", type=Path, required=True)
    parser.add_argument("--verified", type=Path, required=True)
    parser.add_argument("--variants", type=Path)
    parser.add_argument("--variant-evidence", type=Path)
    parser.add_argument("--compatibility", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    pairs = json.loads(args.pairs.read_text(encoding="utf-8"))
    manifests = {(r["topic_id"], r["repo"]): r for r in map(json.loads, args.manifests.read_text(encoding="utf-8").splitlines()) if r["status"] == "compared"}
    verified = {(r["topic_id"], r["repo"]): r for r in map(json.loads, args.verified.read_text(encoding="utf-8").splitlines()) if r["status"] == "verified_archives"}
    compatibility = json.loads(args.compatibility.read_text(encoding="utf-8"))
    if args.variants and args.variant_evidence:
        pairs += json.loads(args.variants.read_text(encoding="utf-8"))
        for r in json.loads(args.variant_evidence.read_text(encoding="utf-8")):
            if r["status"] == "verified_archives":
                verified[(r["topic_id"], r["repo"], r["old_tag"])] = r
                manifests[(r["topic_id"], r["repo"], r["old_tag"])] = r
    hints = []
    for entry in pairs:
        for candidate in entry["candidates"]:
            if candidate["status"] != "pair_selected":
                continue
            key = (entry["topic_id"], candidate["repo"])
            variant_key = key + (candidate["old_tags"][0],)
            if variant_key in manifests:
                key = variant_key
            if key not in manifests:
                continue
            manifest = manifests[key]
            def nros(files):
                return {Path(name).name.lower() for name in files if name.lower().endswith(".nro")}
            if not (nros(manifest["old_files"]) & nros(manifest["new_files"])):
                # Source-code or desktop archives are not Switch update packages.
                continue
            old, new = candidate["old_assets"][0], candidate["new_assets"][0]
            actual = verified.get(key, {})
            old_digest = old.get("digest") or ("sha256:" + actual["old_archive_sha256"] if actual.get("old_archive_sha256") else None)
            new_digest = new.get("digest") or ("sha256:" + actual["new_archive_sha256"] if actual.get("new_archive_sha256") else None)
            if not old_digest or not new_digest:
                continue
            hint = {
                "topic_id": entry["topic_id"], "repo": candidate["repo"], "catalog_version": entry["catalog_version"],
                "old_tag": candidate["old_tags"][0], "old_asset": old["name"], "new_tag": candidate["latest_tag"],
                "new_asset": new["name"], "old_sha256": old_digest, "new_sha256": new_digest,
                "old_hash_origin": "github_published" if old.get("digest") else "measured_official_download",
                "new_hash_origin": "github_published" if new.get("digest") else "measured_official_download",
            }
            # Exact original executable identities permit automatic selection
            # among source repositories and multiple tags for one catalog version.
            old_members = actual.get("old_files",{})
            grouped = {}
            for name, metadata in old_members.items():
                if name.lower().endswith(".nro"):
                    basename = Path(name).name.lower()
                    grouped.setdefault(basename,[]).append(metadata.get("sha256"))
            hint["old_nro_hashes"] = {name: hashes[0] for name,hashes in grouped.items() if len(hashes) == 1 and hashes[0]}
            if old["name"].lower().endswith(".7z") and new["name"].lower().endswith(".7z"):
                old_files, new_files = actual.get("old_files",{}), actual.get("new_files",{})
                if len(old_files) != 1 or len(new_files) != 1:
                    continue
                member = next(iter(old_files))
                if member not in new_files or "/" in member or not member.lower().endswith(".nro"):
                    continue
                hint["archive_member"] = member
                hint["old_member_sha256"] = old_files[member]["sha256"]
                hint["new_member_sha256"] = new_files[member]["sha256"]
                hint["old_member_size"] = old_files[member]["size"]
                hint["new_member_size"] = new_files[member]["size"]
            policy = compatibility.get(candidate["repo"])
            if policy and hint["old_tag"] in policy.get("old_tags",[policy.get("old_tag")]) and policy["new_tag"] == hint["new_tag"]:
                if policy.get("external_allowed_paths"):
                    hint["external_allowed_paths"] = policy["external_allowed_paths"]
                if policy.get("source"):
                    hint["external_compatibility_source"] = policy["source"]
                    hint["external_compatibility_reason"] = policy["reason"]
                if policy.get("package_removal_source"):
                    hint["package_removal_source"] = policy["package_removal_source"]
                if policy.get("root_nro") and policy.get("root_asset_prefix"):
                    hint["root_nro"] = policy["root_nro"]
                    hint["root_asset_prefix"] = policy["root_asset_prefix"]
                    if policy.get("root_parent_switch"): hint["root_parent_switch"] = True
                    if policy.get("root_extra_nros"): hint["root_extra_nros"] = policy["root_extra_nros"]
                if policy.get("preserved_configs"): hint["preserved_configs"] = policy["preserved_configs"]
                if policy.get("blocked_reason"):
                    hint["blocked_reason"] = policy["blocked_reason"]
                    hint["blocker_source"] = policy["blocker_source"]
                if policy.get("removable_configuration_paths"):
                    hint["removable_configuration_paths"] = policy["removable_configuration_paths"]
                if policy.get("retained_removed_paths"):
                    hint["retained_removed_paths"] = policy["retained_removed_paths"]
                if policy.get("shader_regeneration_on_launch"):
                    hint["shader_regeneration_on_launch"] = True
            hints.append(hint)
    args.output.write_text(json.dumps({"schema_version": 1, "entries": hints}, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"{len(hints)} exact hints; {sum('external_compatibility_source' in h for h in hints)} maintainer-backed migrations")


if __name__ == "__main__":
    main()
