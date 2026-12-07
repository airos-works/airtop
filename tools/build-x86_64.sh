#!/usr/bin/env bash
# Cross-builds AirTop for x86_64 air/OS from a Haiku build tree (no sysroot:
# headers from HAIKU_TREE, libraries from HAIKU_BUILD's objects), for trying
# a change on a machine without a compiler. CI packages the real thing.
#   tools/build-x86_64.sh        -> build-x86_64/AirTop
set -euo pipefail
umask 022
ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
WORK=${WORK:-/mnt/HaikuWork}
HAIKU_TREE=${HAIKU_TREE:-$WORK/src/haiku}
HAIKU_BUILD=${HAIKU_BUILD:-$WORK/build/master-x86_64}
CROSS=${CROSS:-$WORK/x399/build/x86_64/cross-tools-x86_64/bin/x86_64-unknown-haiku-}
JOBS=${JOBS:-12}
OBJ=$HAIKU_BUILD/objects/haiku/x86_64/release
TOOLS=$HAIKU_BUILD/objects/linux/x86_64/release/tools
DEVEL=$(ls -d "$HAIKU_BUILD"/build_packages/gcc_syslibs_devel-* | head -1)
RUNTIME=$(ls -d "$HAIKU_BUILD"/build_packages/gcc_syslibs-* | grep -v devel | head -1)
GCCLIB=$(dirname "$(${CROSS}gcc -print-libgcc-file-name)")
H=$HAIKU_TREE/headers
INCLUDES="-nostdinc -I$DEVEL/develop/headers/c++ -I$DEVEL/develop/headers/c++/x86_64-unknown-haiku \
 -I$DEVEL/develop/headers/gcc/include -I$DEVEL/develop/headers/gcc/include-fixed \
 -I$H/glibc -I$H/posix -I$H -I$H/os -I$H/os/app -I$H/os/device -I$H/os/drivers -I$H/os/interface \
 -I$H/os/kernel -I$H/os/net -I$H/os/storage -I$H/os/support -I$H/os/add-ons/graphics \
 -I$H/os/locale -I$H/os/translation -I$H/private/netservices -I$H/os/bluetooth"
LIBS="-L$OBJ/kits -L$OBJ/kits/interface -L$OBJ/kits/device -L$OBJ/kits/network/libnetapi/no-ssl \
 -L$OBJ/system/libnetwork -L$OBJ/system/libroot -L$RUNTIME/lib"
# Link like the Haiku build does: no host start files, libroot as the C library.
START="$OBJ/system/glue/arch/x86_64/crti.o $GCCLIB/crtbegin.o $OBJ/system/glue/start_dyn.o $OBJ/system/glue/init_term_dyn.o"
END="-lroot -lstdc++ -lgcc_s $GCCLIB/libgcc.a $GCCLIB/crtend.o $OBJ/system/glue/arch/x86_64/crtn.o"
make -C "$ROOT" -j"$JOBS" BUILD=build-x86_64 \
	CXX="${CROSS}g++" CPPFLAGS="$INCLUDES" \
	LDFLAGS="-nostdlib $START $LIBS -Wl,-rpath-link,$OBJ/system/libroot" \
	LDLIBS="-lcolumnlistview -lbe -lbnetapi -lnetwork -ldevice $END" \
	RC="$TOOLS/rc/rc" XRES="$TOOLS/xres" MIMESET=true
