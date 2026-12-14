#!/bin/sh
# Creates a self-signed code signing identity in the login keychain, once per Mac.
#
# An ad hoc signature changes with every build, and macOS ties privacy grants (Full Disk Access,
# Accessibility, folder access) to it, so every rebuild asked for them again. Signed with this
# identity, the app keeps the same designated requirement across rebuilds, and grants stick.
# CMake uses the identity automatically when it exists; see doc/development.md.
set -eu

name="Hugin Munin Local Signing"

if security find-identity -p codesigning | grep -q "\"$name\""; then
  echo "\"$name\" already exists."
  exit 0
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat >"$work/cert.cnf" <<EOF
[req]
distinguished_name = dn
prompt = no
[dn]
CN = $name
[ext]
basicConstraints = critical, CA:false
keyUsage = critical, digitalSignature
extendedKeyUsage = critical, codeSigning
EOF

openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -config "$work/cert.cnf" -extensions ext \
  -keyout "$work/key.pem" -out "$work/cert.pem" 2>/dev/null
# The keychain cannot read the newer PKCS#12 encryption that OpenSSL 3 writes by default.
password=$(openssl rand -hex 16)
openssl pkcs12 -export -legacy -inkey "$work/key.pem" -in "$work/cert.pem" -out "$work/id.p12" \
  -passout "pass:$password" 2>/dev/null ||
  openssl pkcs12 -export -inkey "$work/key.pem" -in "$work/cert.pem" -out "$work/id.p12" \
    -passout "pass:$password"
security import "$work/id.p12" -P "$password" -T /usr/bin/codesign

echo "Created \"$name\". Reconfigure with cmake -S . -B build, then rebuild."
