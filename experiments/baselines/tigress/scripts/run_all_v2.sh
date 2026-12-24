#!/bin/bash
# Final consistent re-run: all packages, AddOpaqueKinds=junk config
cd "$(dirname "$0")/.."
P="python3 scripts/pkg_tigress_pipeline.py"

$P --pkg zlib-1.3 --srcdir zlib-1.3 \
   --files "adler32.c,compress.c,crc32.c,deflate.c,gzclose.c,gzlib.c,gzread.c,gzwrite.c,infback.c,inffast.c,inflate.c,inftrees.c,trees.c,uncompr.c,zutil.c" \
   --cppflags="-D_LARGEFILE64_SOURCE=1 -DHAVE_HIDDEN" --incdirs="." --build "make -j8" 2>&1 | tail -3

$P --pkg lua-5.4.0 --srcdir lua-5.4.0 \
   --files "$(cd lua-5.4.0/src && ls *.c | tr '\n' ',' | sed 's/,$//' | sed 's/^/src\//;s/,/,src\//g')" \
   --cppflags="-DLUA_COMPAT_5_3 -DLUA_USE_LINUX" --incdirs="src" --build "make linux" \
   --sed-fix "L + -1->L,L - -1->L,L - 1->L,L + 1->L,L - 2->L,ULLULL->ULL" 2>&1 | tail -3

$P --pkg sqlite-src-3530400 --srcdir sqlite-src-3530400 \
   --files "shell.c" --cppflags="-DSQLITE_THREADSAFE=1" \
   --incdirs="." --build "make -j8" --no-clean 2>&1 | tail -3

$P --pkg tcpdump-4.99.5 --srcdir tcpdump-4.99.5 \
   --files "$(cd tcpdump-4.99.5 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs="." --build "make -j8" 2>&1 | tail -3

$P --pkg libpng-1.6.39 --srcdir libpng-1.6.39 \
   --files "$(cd libpng-1.6.39 && ls png*.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs="." --build "make -j8" 2>&1 | tail -3

$P --pkg libpcap-1.10.5 --srcdir libpcap-1.10.5 \
   --files "$(cd libpcap-1.10.5 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DBUILDING_PCAP -Dpcap_EXPORTS -DHAVE_CONFIG_H" \
   --incdirs="." --build "make -j8" 2>&1 | tail -3

$P --pkg libxml2-2.9.12 --srcdir libxml2-2.9.12 \
   --files "$(cd libxml2-2.9.12 && ls *.c | tr '\n' ',' | sed 's/,$//')" \
   --cppflags="-DHAVE_CONFIG_H" --incdirs=".,include" --build "make -j8" 2>&1 | tail -3

CURL_LIB="easy.c,multi.c,url.c,transfer.c,connect.c,sendf.c,http.c,hostip.c,cookie.c,formdata.c,mime.c,hash.c,llist.c,splay.c,getinfo.c,setopt.c,escape.c,mprintf.c,strdup.c,strcase.c,strerror.c,timeval.c,version.c,base64.c,md5.c,sha256.c,rand.c,content_encoding.c,headers.c,progress.c,curl_addrinfo.c,nonblock.c,select.c,socketpair.c,share.c,slist.c,strtok.c,strtoofft.c,warnless.c,curl_get_line.c"
CURL_FILES="$(cd curl-8.15.0 && for f in src/*.c; do echo -n "${f#src/},"; done | sed 's/,$//' | sed 's/^/src\//;s/,/,src\//g')"
CURL_LIBF="$(echo $CURL_LIB | sed 's/^/lib\//;s/,/,lib\//g')"
$P --pkg curl-8.15.0 --srcdir curl-8.15.0 \
   --files "$CURL_FILES,$CURL_LIBF" \
   --cppflags="-D_GNU_SOURCE -DHAVE_CONFIG_H -DBUILDING_LIBCURL" \
   --incdirs="lib,include,src" --build "make -j8" 2>&1 | tail -3

OSSL_FILES="$(cd openssl-1.1.1/crypto && ls *.c | tr '\n' ',' | sed 's/,$//' | sed 's/^/crypto\//;s/,/,crypto\//g'),crypto/aes/aes_core.c,crypto/sha/sha256.c"
OSSL_CPP="-DOPENSSL_USE_NODELETE -DL_ENDIAN -DOPENSSL_PIC -DOPENSSL_CPUID_OBJ -DOPENSSL_IA32_SSE2 -DOPENSSL_BN_ASM_MONT -DOPENSSL_BN_ASM_MONT5 -DOPENSSL_BN_ASM_GF2m -DSHA1_ASM -DSHA256_ASM -DSHA512_ASM -DKECCAK1600_ASM -DRC4_ASM -DMD5_ASM -DAES_ASM -DVPAES_ASM -DBSAES_ASM -DGHASH_ASM -DECP_NISTZ256_ASM -DX25519_ASM -DPADLOCK_ASM -DPOLY1305_ASM -DNDEBUG"
$P --pkg openssl-1.1.1 --srcdir openssl-1.1.1 \
   --files "$OSSL_FILES" \
   --cppflags="$OSSL_CPP" --incdirs=".,include,crypto,ssl,crypto/include" --build "make -j8" 2>&1 | tail -3

BFD_LIBI="hashtab.c,xmalloc.c,xexit.c,concat.c,obstack.c,argv.c,spaces.c,splay-tree.c,fibheap.c,strerror.c,strsignal.c,make-temp-file.c"
BFD_TOOLS="objdump.c,nm.c,readelf.c,size.c,strings.c,ar.c,objcopy.c,addr2line.c"
BFD_FILES="$(echo $BFD_LIBI | sed 's/^/libiberty\//;s/,/,libiberty\//g'),$(echo $BFD_TOOLS | sed 's/^/binutils\//;s/,/,binutils\//g')"
$P --pkg binutils-2.30 --srcdir binutils-2.30 \
   --files "$BFD_FILES" \
   --cppflags="-DHAVE_CONFIG_H" \
   --incdirs="libiberty,include,binutils,bfd" --build "make -j8" 2>&1 | tail -3

echo ALL_V2_DONE
