#!/bin/bash
# Run the tigress pipeline for all dataset packages.
# Usage:
#   bash run_all_packages.sh              # all packages sequentially
#   bash run_all_packages.sh <pkgkey>     # only the given package
#   bash run_all_parallel.sh              # all packages, N concurrent (see wrapper)
cd "$(dirname "$0")/.."
P="python3 scripts/pkg_tigress_pipeline.py"

run_lua() {
$P --pkg lua-5.4.0 --srcdir lua-5.4.0 \
   --files "$(cd lua-5.4.0/src && ls *.c | tr '\n' ',' | sed 's/,$//' | sed 's/^/src\//;s/,/,src\//g')" \
   --cppflags="-DLUA_COMPAT_5_3 -DLUA_USE_LINUX" --incdirs "src" --build "make linux" 2>&1 | tail -4
}

run_sqlite() {
# shell tool only; amalgamation too large for tigress
$P --pkg sqlite-src-3530400 --srcdir sqlite-src-3530400 \
   --files "shell.c" \
   --cppflags="-DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_RTREE" \
   --incdirs "." --build "make -j16" --no-clean 2>&1 | tail -4
}

run_tcpdump() {
# pcap headers come from the build_orig libpcap prefix (no system libpcap-dev here)
$P --pkg tcpdump-4.99.5 --srcdir tcpdump-4.99.5 \
   --files "$(cd tcpdump-4.99.5 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs ".,../build_orig/libpcap/include" --build "make -j16" 2>&1 | tail -4
}

run_libpng() {
$P --pkg libpng-1.6.39 --srcdir libpng-1.6.39 \
   --files "$(cd libpng-1.6.39 && ls png*.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs "." --build "make -j16" 2>&1 | tail -4
}

run_libpcap() {
$P --pkg libpcap-1.10.5 --srcdir libpcap-1.10.5 \
   --files "$(cd libpcap-1.10.5 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DBUILDING_PCAP -Dpcap_EXPORTS -DHAVE_CONFIG_H" \
   --incdirs "." --build "make -j16" 2>&1 | tail -4
}

run_libxml2() {
# CIL drops libxml2's elfgcchack.h renamings, so obfuscated TUs define the
# plain public names while leftover-original TUs (parser.c) call the
# __internal_alias names. Empty the configure-generated elfgcchack.h before
# building: original TUs then also use plain names and everything links.
$P --pkg libxml2-2.9.12 --srcdir libxml2-2.9.12 \
   --files "$(cd libxml2-2.9.12 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs ".,include" \
   --build ": > elfgcchack.h; make -j16" 2>&1 | tail -4
}

run_curl() {
# tool_help.c excluded: with this glibc/gcc-11 preprocessed input CIL silently
# drops the inithelpscan/helpscan definitions from it (previous run also left
# it original, via a per-TU tigress failure).
CURL_LIB="easy.c,multi.c,url.c,transfer.c,connect.c,sendf.c,http.c,hostip.c,cookie.c,formdata.c,mime.c,hash.c,llist.c,splay.c,getinfo.c,setopt.c,escape.c,mprintf.c,strdup.c,strcase.c,strerror.c,timeval.c,version.c,base64.c,md5.c,sha256.c,rand.c,content_encoding.c,headers.c,progress.c,curl_addrinfo.c,nonblock.c,select.c,socketpair.c,share.c,slist.c,strtok.c,strtoofft.c,warnless.c,curl_get_line.c"
CURL_FILES="$(cd curl-8.15.0 && for f in src/*.c; do [ "${f#src/}" = "tool_help.c" ] && continue; echo -n "${f#src/},"; done | sed 's/,$//' | sed 's/^/src\//;s/,/,src\//g')"
CURL_LIBF="$(echo $CURL_LIB | sed 's/^/lib\//;s/,/,lib\//g')"
$P --pkg curl-8.15.0 --srcdir curl-8.15.0 \
   --files "$CURL_FILES,$CURL_LIBF" \
   --cppflags="-D_GNU_SOURCE -DHAVE_CONFIG_H -DBUILDING_LIBCURL" \
   --incdirs "lib,include,src" \
   --build "make -j16 CFLAG_CURL_SYMBOL_HIDING=" \
   --sed-fix "builtin - built_in_protos->(char **)builtin - built_in_protos,__builtin_ia32_pause()->__asm__ volatile (\"pause\")" 2>&1 | tail -4
}

run_openssl() {
# --no-clean: openssl's make clean deletes generated headers (include/openssl/
# opensslconf.h etc.), which then fall back to the system OpenSSL 3 headers
OSSL_FILES="$(cd openssl-1.1.1/crypto && ls *.c | tr '\n' ',' | sed 's/,$//' | sed 's/^/crypto\//;s/,/,crypto\//g'),crypto/aes/aes_core.c,crypto/sha/sha256.c"
OSSL_CPP="-DOPENSSL_USE_NODELETE -DL_ENDIAN -DOPENSSL_PIC -DOPENSSL_CPUID_OBJ -DOPENSSL_IA32_SSE2 -DOPENSSL_BN_ASM_MONT -DOPENSSL_BN_ASM_MONT5 -DOPENSSL_BN_ASM_GF2m -DSHA1_ASM -DSHA256_ASM -DSHA512_ASM -DKECCAK1600_ASM -DRC4_ASM -DMD5_ASM -DAES_ASM -DVPAES_ASM -DBSAES_ASM -DGHASH_ASM -DECP_NISTZ256_ASM -DX25519_ASM -DPADLOCK_ASM -DPOLY1305_ASM -DNDEBUG -DOPENSSL_API_COMPAT=0x10100000L"
$P --pkg openssl-1.1.1 --srcdir openssl-1.1.1 \
   --files "$OSSL_FILES" \
   --cppflags="$OSSL_CPP" --incdirs ".,include,crypto,crypto/include,ssl" --build "make -j16" --no-clean 2>&1 | tail -4
}

run_binutils() {
# --no-clean: make clean deletes the generated bfd/bfd.h that the tool TUs
# need for preprocessing
BFD_LIBI="hashtab.c,xmalloc.c,xexit.c,concat.c,obstack.c,argv.c,spaces.c,splay-tree.c,fibheap.c,strerror.c,strsignal.c,make-temp-file.c"
BFD_TOOLS="objdump.c,nm.c,readelf.c,size.c,strings.c,ar.c,objcopy.c,addr2line.c"
BFD_FILES="$(echo $BFD_LIBI | sed 's/^/libiberty\//;s/,/,libiberty\//g'),$(echo $BFD_TOOLS | sed 's/^/binutils\//;s/,/,binutils\//g')"
$P --pkg binutils-2.30 --srcdir binutils-2.30 \
   --files "$BFD_FILES" \
   --cppflags="-DHAVE_CONFIG_H" \
   --incdirs "libiberty,include,binutils,bfd" --build "make -j16" --no-clean 2>&1 | tail -4
}

run_zlib() {
$P --pkg zlib-1.3 --srcdir zlib-1.3 \
   --files "$(cd zlib-1.3 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-D_LARGEFILE64_SOURCE=1 -DHAVE_HIDDEN" --incdirs "." --build "make -j16" 2>&1 | tail -4
}

run_coreutils() {
# gnulib (lib/) + all programs (src/)
# --no-clean: gnulib's generated replacement headers (lib/fcntl.h defining
# O_BINARY, lib/sys/stat.h defining S_IXUGO, etc.) are deleted by make clean;
# without them the preprocessed text has bare identifiers CIL cannot resolve.
# CIL turns __builtin_mul_overflow into an extern call to the non-existent
# __builtin_mul_overflow_p; map it back to the real builtin (and fix the
# xalloc dummy-result argument CIL mangled into a non-pointer).
# lib/xstrtol.c excluded: its xstrtol-impl.h macro trick produces a static
# forward-decl followed by the non-static definition of xstrtoul/xstrtoull;
# CIL silently drops those definitions, breaking every program's link.
COREUTILS_FILES="$(cd coreutils-8.30 && { ls lib/*.c src/*.c; } | grep -v '^lib/xstrtol.c$' | tr '\n' ',' | sed 's/,$//')"
$P --pkg coreutils-8.30 --srcdir coreutils-8.30 \
   --files "$COREUTILS_FILES" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs ".,lib,src" --build "make -j16" --no-clean \
   --sed-fix "__builtin_mul_overflow_p(->__builtin_mul_overflow(,__builtin_mul_overflow_p (->__builtin_mul_overflow (,(__xalloc_count_type )1)->(& (__xalloc_count_type ){1}))" 2>&1 | tail -4
}

case "${1:-all}" in
    lua) run_lua ;;
    sqlite) run_sqlite ;;
    tcpdump) run_tcpdump ;;
    libpng) run_libpng ;;
    libpcap) run_libpcap ;;
    libxml2) run_libxml2 ;;
    curl) run_curl ;;
    openssl) run_openssl ;;
    binutils) run_binutils ;;
    zlib) run_zlib ;;
    coreutils) run_coreutils ;;
    all)
        run_zlib
        run_lua
        run_sqlite
        run_tcpdump
        run_libpng
        run_libpcap
        run_libxml2
        run_curl
        run_openssl
        run_binutils
        run_coreutils
        echo PACKAGES_DONE
        ;;
esac
