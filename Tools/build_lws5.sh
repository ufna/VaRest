#!/usr/bin/env bash
# Maintainer build only. Runs outside UBT. Never replaces an existing SDK.
set -euo pipefail
E=${1:?pass UE Engine directory}
destination=${2:?pass a new destination}
test ! -e "$destination" || { echo "Destination already exists" >&2; exit 1; }
tools=$(cd "$(dirname "$0")" && pwd)
revision=5f39aa483715b813f4d85a692fcb361b5d8d0c1b
sha=1ec4e69fbd9fb2f81e9f59ec62bf6eb12e304c93c4675ca9714d85d64d71155d
R=$(mktemp -d)
trap 'python3 -I -c "import shutil,sys;shutil.rmtree(sys.argv[1])" "$R"' EXIT
export LC_ALL=C SOURCE_DATE_EPOCH=1793360367
curl -fsSL "https://codeload.github.com/warmcat/libwebsockets/tar.gz/$revision" -o "$R/lib.tar.gz"
echo "$sha  $R/lib.tar.gz" | sha256sum --check
mkdir "$R/lws"
tar -xzf "$R/lib.tar.gz" --strip-components=1 -C "$R/lws"
patch -d "$R/lws" -p1 --fuzz=0 < "$tools/lws5-route.patch"
cp -f "$tools/../Source/ThirdParty/VaRestPrivateLws/include/Linux/x86_64-unknown-linux-gnu/VaRestPrivateLws/varest_numeric.h" "$R/lws/include/libwebsockets/"
arch=x86_64-unknown-linux-gnu
sdk=$(echo "$E"/Extras/ThirdPartyNotUE/SDKs/HostLinux/Linux_x64/v26*/"$arch")
openssl=$E/Source/ThirdParty/OpenSSL/1.1.1t
cmake -G Ninja -S "$R/lws" -B "$R/lbuild" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$sdk/bin/clang" \
    -DCMAKE_CXX_COMPILER="$sdk/bin/clang++" \
    -DCMAKE_SYSROOT="$sdk" \
    -DCMAKE_C_FLAGS="-ffile-prefix-map=$R=. -ffile-prefix-map=$E=Engine -fvisibility=hidden -fuse-ld=lld -Wno-unused-command-line-argument" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_INSTALL_PREFIX="$R/out" \
    -DLWS_WITHOUT_TESTAPPS=ON \
    -DLWS_WITHOUT_TEST_SERVER=ON \
    -DLWS_WITH_SHARED=OFF \
    -DLWS_WITH_STATIC=ON \
    -DDISABLE_WERROR=OFF \
    -DLWS_WITH_LIBCAP=OFF \
    -DLWS_WITH_SPAWN=OFF \
    -DLWS_WITH_SSL=ON \
    -DLWS_WITH_GNUTLS=OFF \
    -DLWS_WITH_GENCRYPTO=ON \
    -DLWS_WITH_HL=OFF \
    -DLWS_WITH_DIR=OFF \
    -DLWS_WITH_DLO=OFF \
    -DLWS_WITH_LEJP_CONF=OFF \
    -DLWS_WITH_GZINFLATE=OFF \
    -DLWS_WITH_FILE_OPS=OFF \
    -DLWS_WITH_CACHE_BLOB=OFF \
    -DLWS_WITH_CACHE_NSCOOKIEJAR=OFF \
    -DLWS_WITH_JSONRPC=OFF \
    -DLWS_WITH_LHP=OFF \
    -DLWS_WITH_LHP_UA_FLASH=OFF \
    -DLWS_WITH_MD=OFF \
    -DLWS_WITH_WOL=OFF \
    -DLWS_WITH_JPEG=OFF \
    -DLWS_WITH_GIF=OFF \
    -DLWS_WITH_SVG=OFF \
    -DLWS_WITH_UPNG=OFF \
    -DLWS_WITH_NETLINK=OFF \
    -DLWS_WITH_AV1_ENCODE=OFF \
    -DLWS_WITH_TLS_KEYLOG=OFF \
    -DLWS_WITH_HTTP_BASIC_AUTH=ON \
    -DLWS_WITH_HTTP_DIGEST_AUTH=OFF \
    -DLWS_WITH_CBOR_FLOAT=OFF \
    -DLWS_WITH_EVLIB_PLUGINS=OFF \
    -DLWS_SSL_CLIENT_USE_OS_CA_CERTS=OFF \
    -DOPENSSL_INCLUDE_DIR="$openssl/include/Unix" \
    -DOPENSSL_SSL_LIBRARY="$openssl/lib/Unix/$arch/libssl.a" \
    -DOPENSSL_CRYPTO_LIBRARY="$openssl/lib/Unix/$arch/libcrypto.a" \
    -DLWS_WITHOUT_SERVER=ON \
    -DLWS_WITH_SECURE_STREAMS=OFF \
    -DLWS_WITH_SYS_ASYNC_DNS=OFF \
    -DLWS_WITH_SYS_SMD=OFF \
    -DLWS_WITH_HTTP2=OFF \
    -DLWS_WITH_HTTP3=OFF \
    -DLWS_ROLE_QUIC=OFF \
    -DLWS_WITHOUT_EXTENSIONS=ON \
    -DLWS_WITH_ZLIB=OFF \
    -DLWS_WITH_MINIMAL_EXAMPLES=OFF \
    -DLWS_WITH_LEJP=OFF \
    -DLWS_WITHOUT_DAEMONIZE=ON \
    -DLWS_WITH_PLUGINS=OFF \
    -DLWS_WITH_EXTERNAL_POLL=ON \
    -DLWS_WITH_TLS_SESSIONS=OFF \
    -DLWS_WITH_SYS_NTPCLIENT=OFF \
    -DLWS_WITH_SYS_DHCP_CLIENT=OFF \
    -DLWS_WITH_SYS_DHCP_CLIENT_IPV6=OFF \
    -DLWS_WITH_SYS_SMD=OFF \
    -DLWS_WITHOUT_BUILTIN_SHA1=ON
sed -i "s|$R/||g" "$R/lbuild/lws_config.h"
cmake --build "$R/lbuild" --target install -j12

# Isolate every definition, including data, from UE's separate LWS copy.
binary="$R/out/lib/libwebsockets.a"
llvm-nm --defined-only --extern-only -j "$binary" | sort -u | awk '$1 ~ /^[A-Za-z_][A-Za-z0-9_]*$/ { print $1, "vr51_" $1 }' > "$R/rename"
sdkout="$R/sdk"
mkdir "$sdkout"
cp -rf "$R/out/include" "$sdkout/"
sed -i "s|$R/||g" "$sdkout/include/lws_config.h"
cp -f "$R/lws/LICENSE" "$sdkout/"
awk '$1 ~ /^(lws_|lwsl_|varest_private3_)/ { print "#define", $1, $2 }' "$R/rename" > "$sdkout/include/vr51_names.h"
llvm-objcopy --redefine-syms="$R/rename" "$binary" "$sdkout/libvarest_lws5.a"
python3 -I - "$sdkout" "$sha" "$revision" "$R" "$E" "$tools" <<'PY'
import hashlib, json, pathlib, re, sys
root = pathlib.Path(sys.argv[1])
files = {}
for path in sorted(root.rglob('*')):
    if path.is_file():
        blob = path.read_bytes()
        if path.suffix == '.h' or path.name == 'LICENSE':
            # Do not let a trailing space turn into a preprocessor continuation.
            lines = [line.rstrip() if not line.rstrip().endswith(b'\\') else line for line in blob.splitlines()]
            # Normalize mixed leading whitespace in upstream headers without touching tokens.
            lines = [re.sub(rb'^[ \t]* \t[ \t]*', lambda m: m[0].expandtabs(8), line) for line in lines]
            blob = b'\n'.join(lines).rstrip() + b'\n'
            path.write_bytes(blob)
        if any(s.encode() in blob for s in sys.argv[4:]):
            raise SystemExit(f'absolute build path in {path.name}')
        files[path.relative_to(root).as_posix()] = hashlib.sha256(blob).hexdigest()
(root / 'provenance.json').write_text(json.dumps(dict(version='5.1.0', upstream='warmcat/libwebsockets',
    revision=sys.argv[3], source_sha256=sys.argv[2], target='Linux-x86_64', toolchain='UE v26 clang 20.1.8',
    recipe='Tools/build_lws5.sh', recipe_sha256=hashlib.sha256((pathlib.Path(sys.argv[6]) / 'build_lws5.sh').read_bytes()).hexdigest(),
    patch_sha256=hashlib.sha256((pathlib.Path(sys.argv[6]) / 'lws5-route.patch').read_bytes()).hexdigest(), sha256=files), indent=2)+'\n')
PY
cp -rT -- "$sdkout" "$destination"
