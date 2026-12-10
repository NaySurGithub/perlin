#!/usr/bin/env python3
"""Prepare a pinned Android release key and verify APK update identity."""

import argparse
import base64
import hashlib
import os
from pathlib import Path
import re
import subprocess

PACKAGE_ID = 'io.perlin.client'
SIGNING_VARIABLES = (
    'ANDROID_KEYSTORE_BASE64',
    'ANDROID_KEYSTORE_PASSWORD',
    'ANDROID_KEY_ALIAS',
    'ANDROID_KEY_PASSWORD',
    'ANDROID_SIGNING_CERT_SHA256',
)


def fingerprint(value):
    normalized = value.strip().replace(':', '').lower()
    if not re.fullmatch(r'[0-9a-f]{64}', normalized):
        raise ValueError('ANDROID_SIGNING_CERT_SHA256 must be a SHA-256 certificate fingerprint')
    return normalized


def version_code(value):
    code = int(value)
    if not 1 <= code <= 2100000000:
        raise ValueError('Android version code out of range')
    return code


def prepare(path, env):
    missing = [name for name in SIGNING_VARIABLES if not env.get(name)]
    if missing:
        raise ValueError('Missing Android release signing configuration: ' + ', '.join(missing)
                         + '. See docs/auto-update.md; never publish a debug-signed replacement.')
    expected = fingerprint(env['ANDROID_SIGNING_CERT_SHA256'])
    try:
        data = base64.b64decode(''.join(env['ANDROID_KEYSTORE_BASE64'].split()), validate=True)
    except ValueError:
        raise ValueError('ANDROID_KEYSTORE_BASE64 is not valid base64') from None
    if not data:
        raise ValueError('Android release keystore is empty')
    # Never persist signing keys in the workspace or a shared build cache.
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
        # Password is passed through the environment, not the command line.
        result = subprocess.run(
            ['keytool', '-exportcert', '-keystore', str(path),
             '-alias', env['ANDROID_KEY_ALIAS'], '-storepass:env', 'ANDROID_KEYSTORE_PASSWORD'],
            env=dict(env), capture_output=True, check=False,
        )
        if result.returncode != 0 or not result.stdout:
            raise ValueError('Cannot read Android signing certificate; check the keystore, alias and password')
        actual = hashlib.sha256(result.stdout).hexdigest()
        if actual != expected:
            raise ValueError(f'Android signing certificate changed: expected {expected}, got {actual}')
        return actual
    except BaseException:
        path.unlink(missing_ok=True)
        raise


def verify_identity(badging, certificates, expected_version, expected_cert=None):
    package = re.search(r"^package: name='([^']+)' versionCode='([0-9]+)'", badging, re.MULTILINE)
    if not package or package.group(1) != PACKAGE_ID:
        raise ValueError(f'APK package ID must be {PACKAGE_ID}')
    if version_code(package.group(2)) != version_code(expected_version):
        raise ValueError('APK versionCode does not match the expected build number')
    signers = re.findall(r'^Signer #\d+ certificate SHA-256 digest:\s*([0-9a-fA-F:]+)\s*$',
                         certificates, re.MULTILINE)
    if len(signers) != 1:
        raise ValueError('Expected exactly one APK signing certificate')
    actual = fingerprint(signers[0])
    if expected_cert is not None and actual != fingerprint(expected_cert):
        raise ValueError(f'APK signing certificate changed: expected {fingerprint(expected_cert)}, got {actual}')
    return actual


def verify(apk, build_tools, expected_version, expected_cert):
    badging = subprocess.check_output([str(build_tools / 'aapt'), 'dump', 'badging', str(apk)], text=True)
    certificates = subprocess.check_output(
        [str(build_tools / 'apksigner'), 'verify', '--print-certs', str(apk)], text=True)
    return verify_identity(badging, certificates, expected_version, expected_cert)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    prepare_parser = sub.add_parser('prepare')
    prepare_parser.add_argument('keystore', type=Path)
    verify_parser = sub.add_parser('verify')
    verify_parser.add_argument('apk', type=Path)
    verify_parser.add_argument('--build-tools', type=Path, required=True)
    verify_parser.add_argument('--version-code', type=version_code, required=True)
    verify_parser.add_argument('--require-pinned-cert', action='store_true')
    args = parser.parse_args()
    try:
        if args.command == 'prepare':
            actual = prepare(args.keystore, os.environ)
        else:
            expected = os.environ.get('ANDROID_SIGNING_CERT_SHA256') or None
            if args.require_pinned_cert and expected is None:
                raise ValueError('Missing ANDROID_SIGNING_CERT_SHA256; refusing to publish APK')
            actual = verify(args.apk, args.build_tools, args.version_code, expected)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Android signing verification failed: {error}\n')
    print(f'Android signing certificate SHA-256: {actual}')


if __name__ == '__main__':
    main()
