#!/usr/bin/env bash
# Makes the self-signed code-signing certificate the release workflow signs the engine with, once:
# every release is signed by it, so every setup trusts the same certificate. Keep the .pfx and its
# password safe (outside the repository): losing them means a new certificate, and installs of older
# setups keep trusting the old one.
#
#   tools/new-signing-cert.sh [out-dir]          writes signing.pfx, signing.pfx.password, signing.cer
#   tools/new-signing-cert.sh [out-dir] --set-secrets
#                                                and stores them as the repository's secrets
#                                                SIGNING_PFX_BASE64 and SIGNING_PFX_PASSWORD (gh CLI)
set -euo pipefail

out="${1:-$HOME/.local/share/quest-to-speech-engine-signing}"
[[ "$out" == --* ]] && out="$HOME/.local/share/quest-to-speech-engine-signing"
set_secrets=false
for arg in "$@"; do [[ "$arg" == --set-secrets ]] && set_secrets=true; done

if [[ -e "$out/signing.pfx" ]]; then
    echo "$out/signing.pfx exists already: not replacing it" >&2
else
    mkdir -p "$out"
    chmod 700 "$out"
    work="$(mktemp -d)"
    trap 'rm -rf "$work"' EXIT
    cat > "$work/req.cnf" <<'CNF'
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = Quest To Speech StyleTTS2 Engine
[ext]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = codeSigning
subjectKeyIdentifier = hash
CNF
    openssl req -x509 -newkey rsa:3072 -sha256 -days 3650 -nodes -config "$work/req.cnf" \
        -keyout "$work/key.pem" -out "$work/cert.pem" 2>/dev/null
    openssl rand -base64 33 | tr -d '\n' > "$out/signing.pfx.password"
    openssl pkcs12 -export -inkey "$work/key.pem" -in "$work/cert.pem" -name "Quest To Speech StyleTTS2 Engine" \
        -passout "file:$out/signing.pfx.password" -out "$out/signing.pfx"
    openssl x509 -in "$work/cert.pem" -outform der -out "$out/signing.cer"
    chmod 600 "$out"/signing.pfx "$out"/signing.pfx.password
    echo "made $out/signing.pfx (password in signing.pfx.password)"
fi
openssl x509 -in "$out/signing.cer" -inform der -noout -subject -enddate -fingerprint -sha1

if $set_secrets; then
    # The repository behind origin (with upstream also a remote, gh would not know which one).
    repo="$(git -C "$(dirname "$0")" remote get-url origin | sed -E 's#^(git@github\.com:|https://github\.com/)##; s#\.git$##')"
    base64 -w0 "$out/signing.pfx" | gh secret set SIGNING_PFX_BASE64 -R "$repo"
    gh secret set SIGNING_PFX_PASSWORD -R "$repo" < "$out/signing.pfx.password"
    echo "stored SIGNING_PFX_BASE64 and SIGNING_PFX_PASSWORD in $repo"
fi
