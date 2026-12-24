#!/bin/bash
# Build all dataset packages normally (orig artifacts stay in their source trees)
set -x
cd "$(dirname "$0")/.."
B=$(pwd)

# zlib: build in-tree, then create a prefix layout for dependents
cd $B/zlib-1.3 && ./configure --prefix=$B/build_orig/zlib > /tmp/cfg_zlib.log 2>&1 && make -j16 > /tmp/mk_zlib.log 2>&1 && make install > /tmp/ins_zlib.log 2>&1 && echo ZLIB_OK
mkdir -p $B/build_orig/zlib/include $B/build_orig/zlib/lib
ln -sf $B/zlib-1.3/zlib.h $B/zlib-1.3/zconf.h $B/build_orig/zlib/include/
ln -sf $B/zlib-1.3/libz.a $B/build_orig/zlib/lib/

# libpcap
cd $B/libpcap-1.10.5 && ./configure --prefix=$B/build_orig/libpcap > /tmp/cfg_libpcap.log 2>&1 && make -j16 > /tmp/mk_libpcap.log 2>&1 && make install > /tmp/ins_libpcap.log 2>&1 && echo LIBPCAP_OK

# tcpdump (needs libpcap; -O0 both sides: flattened mega-switch makes gcc pathological at -O1/-O2)
cd $B/tcpdump-4.99.5 && PATH=$B/build_orig/libpcap/bin:$PATH CFLAGS="-g -O0" ./configure --prefix=$B/build_orig/tcpdump > /tmp/cfg_tcpdump.log 2>&1 && make -j16 > /tmp/mk_tcpdump.log 2>&1 && echo TCPDUMP_OK

# libpng (needs zlib)
cd $B/libpng-1.6.39 && ./configure --with-zlib-prefix=$B/build_orig/zlib --prefix=$B/build_orig/libpng > /tmp/cfg_libpng.log 2>&1 && make -j16 > /tmp/mk_libpng.log 2>&1 && echo LIBPNG_OK

# lua
cd $B/lua-5.4.0 && make linux > /tmp/mk_lua.log 2>&1 && echo LUA_OK

# sqlite
cd $B/sqlite-src-3530400 && ./configure --prefix=$B/build_orig/sqlite > /tmp/cfg_sqlite.log 2>&1 && make -j16 > /tmp/mk_sqlite.log 2>&1 && echo SQLITE_OK

# libxml2
cd $B/libxml2-2.9.12 && ./configure --without-python --prefix=$B/build_orig/libxml2 > /tmp/cfg_libxml2.log 2>&1 && make -j16 > /tmp/mk_libxml2.log 2>&1 && echo LIBXML2_OK

# curl
cd $B/curl-8.15.0 && ./configure --without-ssl --without-libpsl --prefix=$B/build_orig/curl > /tmp/cfg_curl.log 2>&1 && make -j16 > /tmp/mk_curl.log 2>&1 && echo CURL_OK

# openssl
cd $B/openssl-1.1.1 && ./config --prefix=$B/build_orig/openssl > /tmp/cfg_openssl.log 2>&1 && make -j16 > /tmp/mk_openssl.log 2>&1 && echo OPENSSL_OK

# binutils
cd $B/binutils-2.30 && ./configure --disable-werror --prefix=$B/build_orig/binutils > /tmp/cfg_binutils.log 2>&1 && make -j16 > /tmp/mk_binutils.log 2>&1 && echo BINUTILS_OK

# coreutils (fresh pipeline run; gnulib + all programs)
cd $B/coreutils-8.30 && ./configure --prefix=$B/build_orig/coreutils > /tmp/cfg_coreutils.log 2>&1 && make -j16 > /tmp/mk_coreutils.log 2>&1 && echo COREUTILS_OK

echo ALL_BUILDS_DONE
