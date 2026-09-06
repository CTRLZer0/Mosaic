#!/usr/bin/env python3
"""Resolve Mosaic's Apple Development team and identity without hardcoded account data."""
from __future__ import annotations

import argparse
import datetime as dt
import glob
import hashlib
import os
import plistlib
import re
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--bundle-id", default="dev.mosaic.Mobile")
parser.add_argument("--profiles-dir", default=os.path.expanduser("~/Library/Developer/Xcode/UserData/Provisioning Profiles"))
args = parser.parse_args()
team_override = os.environ.get("MOSAIC_DEVELOPMENT_TEAM", "").strip()
identity_override = os.environ.get("MOSAIC_SIGN_IDENTITY", "").strip().upper()

identity_output = subprocess.run(
    ["security", "find-identity", "-v", "-p", "codesigning"],
    capture_output=True, text=True, check=True,
).stdout
valid_identities = set(re.findall(r"\b([0-9A-Fa-f]{40})\b", identity_output.upper()))
if identity_override and identity_override not in valid_identities:
    raise SystemExit("MOSAIC_SIGN_IDENTITY is not a valid code-signing identity in the keychain")

now = dt.datetime.now(dt.timezone.utc)
candidates = []
for path in glob.glob(os.path.join(args.profiles_dir, "*.mobileprovision")):
    decoded = subprocess.run(["security", "cms", "-D", "-i", path], capture_output=True)
    if decoded.returncode != 0:
        continue
    try:
        profile = plistlib.loads(decoded.stdout)
    except Exception:
        continue
    entitlements = profile.get("Entitlements", {})
    app_id = str(entitlements.get("application-identifier", ""))
    if not app_id.endswith("." + args.bundle_id):
        continue
    teams = profile.get("TeamIdentifier") or []
    team = str(teams[0]) if teams else str(entitlements.get("com.apple.developer.team-identifier", ""))
    if not team or (team_override and team != team_override):
        continue
    expiration = profile.get("ExpirationDate")
    if expiration is not None:
        if expiration.tzinfo is None:
            expiration = expiration.replace(tzinfo=dt.timezone.utc)
        if expiration <= now:
            continue
    cert_hashes = [hashlib.sha1(bytes(cert)).hexdigest().upper() for cert in profile.get("DeveloperCertificates", [])]
    if identity_override:
        identity = identity_override if identity_override in cert_hashes else ""
    else:
        identity = next((sha for sha in cert_hashes if sha in valid_identities), "")
    if not identity:
        continue
    candidates.append((expiration or dt.datetime.min.replace(tzinfo=dt.timezone.utc), team, identity))

if not candidates:
    raise SystemExit(f"No usable provisioning profile + keychain identity found for {args.bundle_id}")
candidates.sort(reverse=True)
_, team, identity = candidates[0]
print(team)
print(identity)
