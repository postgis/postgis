#!/usr/bin/env bash

set -e

if [ "$SRC" == "" ]; then
    echo "SRC env var not defined"
    exit 1
fi

if [ "$OUT" == "" ]; then
    echo "OUT env var not defined"
    exit 1
fi

if [ "$CXX" == "" ]; then
    echo "CXX env var not defined"
    exit 1
fi

if [ "$CC" == "" ]; then
    echo "CC env var not defined"
    exit 1
fi

POSTGIS_SOURCE_DIR="${POSTGIS_SOURCE_DIR:-$(cd "$(dirname "$0")/.." && pwd)}"
POSTGIS_BUILD_DIR="${POSTGIS_BUILD_DIR:-$POSTGIS_SOURCE_DIR}"
FUZZERS_DIR="$POSTGIS_SOURCE_DIR/fuzzers"
JSON_C_LIBS=$(pkg-config --libs json-c)
GEOS_LIBS=$(geos-config --clibs)
PROJ_LIBS=$(pkg-config --libs proj)
if command -v xml2-config >/dev/null 2>&1; then
    XML2_LIBS=$(xml2-config --libs)
else
    XML2_LIBS=$(pkg-config --libs libxml-2.0)
fi
GDAL_CFLAGS=$(gdal-config --cflags)
GDAL_LIBS=$(gdal-config --libs)
if pkg-config --exists libprotobuf-c 2>/dev/null; then
    PROTOBUF_C_CFLAGS=$(pkg-config --cflags libprotobuf-c)
    PROTOBUF_C_LIBS=$(pkg-config --libs libprotobuf-c)
else
    PROTOBUF_C_CFLAGS=""
    PROTOBUF_C_LIBS=""
fi
GMP_CFLAGS=$(pkg-config --cflags gmp 2>/dev/null || true)
# Reuse the GMP flags that configure selected for the raster archive.
GMP_LIBS=$(sed -n 's/^GMP_LIBS = //p' "$POSTGIS_BUILD_DIR/raster/rt_core/Makefile" 2>/dev/null || true)
if [ -z "$GMP_LIBS" ]; then
    GMP_LIBS=$(pkg-config --libs gmp 2>/dev/null || echo "-lgmp")
fi
POSTGIS_FUZZER_LIBS="$JSON_C_LIBS $GEOS_LIBS $PROJ_LIBS $XML2_LIBS"
POSTGIS_PACKAGE_RUNTIME_LIBS="${POSTGIS_PACKAGE_RUNTIME_LIBS:-1}"

target_local_cflags()
{
    case "$1" in
		raster_deserialize_fuzzer|raster_wkb_fuzzer)
            echo "-I$POSTGIS_SOURCE_DIR/raster/rt_core -I$POSTGIS_BUILD_DIR/raster/rt_core -I$POSTGIS_SOURCE_DIR/raster -I$POSTGIS_BUILD_DIR/raster -I$POSTGIS_SOURCE_DIR -I$POSTGIS_BUILD_DIR"
            ;;
		distance2d_property_fuzzer)
            echo "-I$POSTGIS_SOURCE_DIR -I$POSTGIS_BUILD_DIR"
            ;;
    esac
}

target_cflags()
{
    case "$1" in
		raster_deserialize_fuzzer|raster_wkb_fuzzer)
            echo "$GDAL_CFLAGS"
            ;;
		distance2d_property_fuzzer)
            echo "$GMP_CFLAGS"
            ;;
    esac
}

target_libs()
{
    case "$1" in
		raster_deserialize_fuzzer|raster_wkb_fuzzer)
            echo "$POSTGIS_BUILD_DIR/raster/rt_core/librtcore.a $GDAL_LIBS $GMP_LIBS"
            ;;
		distance2d_property_fuzzer)
            echo "$GMP_LIBS"
            ;;
    esac
}

build_mvt_fuzzer()
{
    fuzzerName=$1
    sourceFilename=$2
    mvt_pb_dir=""
    mvt_tmp_dir=$(mktemp -d)

    if [ "$PROTOBUF_C_LIBS" != "" ]; then
        if [ -f "$POSTGIS_BUILD_DIR/postgis/vector_tile.pb-c.c" ] && \
           [ -f "$POSTGIS_BUILD_DIR/postgis/vector_tile.pb-c.h" ]; then
            mvt_pb_dir="$POSTGIS_BUILD_DIR/postgis"
        elif command -v protoc-c >/dev/null 2>&1; then
            mkdir -p "$mvt_tmp_dir/pb"
            protoc-c -I"$POSTGIS_SOURCE_DIR/postgis" --c_out="$mvt_tmp_dir/pb" \
                "$POSTGIS_SOURCE_DIR/postgis/vector_tile.proto"
            mvt_pb_dir="$mvt_tmp_dir/pb"
        fi
    fi

    if [ "$mvt_pb_dir" = "" ]; then
        rm -rf "$mvt_tmp_dir"
        build_fuzzer "$fuzzerName" "$sourceFilename"
        return
    fi

    echo "Building fuzzer $fuzzerName"
    fuzzerObj="$mvt_tmp_dir/fuzzer.o"
    decodeObj="$mvt_tmp_dir/mvt_decode.o"
    pbObj="$mvt_tmp_dir/vector_tile.pb-c.o"
    mvt_cflags="-DHAVE_LIBPROTOBUF $PROTOBUF_C_CFLAGS -I$POSTGIS_SOURCE_DIR/postgis -I$mvt_pb_dir -I$POSTGIS_SOURCE_DIR/liblwgeom -I$POSTGIS_BUILD_DIR/liblwgeom -I$POSTGIS_SOURCE_DIR -I$POSTGIS_BUILD_DIR"

    "$CC" $CFLAGS $mvt_cflags $CPPFLAGS -c "$sourceFilename" -o "$fuzzerObj"
    "$CC" $CFLAGS $mvt_cflags $CPPFLAGS -c "$POSTGIS_SOURCE_DIR/postgis/mvt_decode.c" -o "$decodeObj"
    "$CC" $CFLAGS $mvt_cflags $CPPFLAGS -c "$mvt_pb_dir/vector_tile.pb-c.c" -o "$pbObj"

    "$CXX" $CXXFLAGS -std=c++11 -I"$POSTGIS_SOURCE_DIR/liblwgeom" -I"$POSTGIS_BUILD_DIR/liblwgeom" $CPPFLAGS \
        "$fuzzerObj" "$decodeObj" "$pbObj" -o "$OUT/$fuzzerName" \
        $LDFLAGS \
        -lFuzzingEngine -lstdc++ \
        "$POSTGIS_BUILD_DIR/liblwgeom/.libs/liblwgeom.a" $POSTGIS_FUZZER_LIBS $PROTOBUF_C_LIBS

    rm -rf "$mvt_tmp_dir"
}

build_fuzzer()
{
    fuzzerName=$1
    sourceFilename=$2
    extension=${sourceFilename##*.}
    objectFile=""

    echo "Building fuzzer $fuzzerName"

    if [ "$extension" = "c" ]; then
        objectFile=$(mktemp)
        "$CC" $CFLAGS -I"$POSTGIS_SOURCE_DIR/liblwgeom" -I"$POSTGIS_BUILD_DIR/liblwgeom" $(target_local_cflags "$fuzzerName") $CPPFLAGS $(target_cflags "$fuzzerName") \
            -c "$sourceFilename" -o "$objectFile"
        sourceFilename=$objectFile
    fi

    "$CXX" $CXXFLAGS -std=c++11 -I"$POSTGIS_SOURCE_DIR/liblwgeom" -I"$POSTGIS_BUILD_DIR/liblwgeom" \
        $(target_local_cflags "$fuzzerName") $(target_cflags "$fuzzerName") $CPPFLAGS \
        "$sourceFilename" -o "$OUT/$fuzzerName" \
        $LDFLAGS \
        -lFuzzingEngine -lstdc++ $(target_libs "$fuzzerName") \
        "$POSTGIS_BUILD_DIR/liblwgeom/.libs/liblwgeom.a" $POSTGIS_FUZZER_LIBS

    if [ "$objectFile" != "" ]; then
        rm -f "$objectFile"
    fi
}

package_runtime_libs()
{
    mkdir -p "$OUT/lib"

    for fuzzer in "$OUT"/*_fuzzer; do
        [ -f "$fuzzer" ] || continue

        if command -v patchelf >/dev/null 2>&1; then
            patchelf --set-rpath '$ORIGIN/lib' "$fuzzer"
        fi

        while read -r lib; do
            [ -f "$lib" ] || continue

            base="$(basename "$lib")"
            case "$base" in
                libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|librt.so.*|libgcc_s.so.*|ld-linux*.so.*|linux-vdso.so.*|libresolv.so.*)
                    continue
                    ;;
            esac

            cp --update=none "$lib" "$OUT/lib/" || true
        done < <(ldd "$fuzzer" | awk '/=> \// {print $3}')
    done

    if command -v patchelf >/dev/null 2>&1; then
        patchelf --set-rpath '$ORIGIN' "$OUT"/lib/*.so* 2>/dev/null || true
    fi
}

for F in "$FUZZERS_DIR"/*_fuzzer.cpp; do
    [ -e "$F" ] || continue
    fuzzerName=$(basename "$F" .cpp)
    build_fuzzer "$fuzzerName" "$F"
done

for F in "$FUZZERS_DIR"/*_fuzzer.c; do
    [ -e "$F" ] || continue
    fuzzerName=$(basename "$F" .c)
    if [ "$fuzzerName" = "mvt_import_fuzzer" ]; then
        build_mvt_fuzzer "$fuzzerName" "$F"
    else
        build_fuzzer "$fuzzerName" "$F"
    fi
done

for artifact in "$FUZZERS_DIR"/*.dict "$FUZZERS_DIR"/*.options "$FUZZERS_DIR"/*.zip; do
    [ -e "$artifact" ] || continue
    cp "$artifact" "$OUT/"
done

if [ "$POSTGIS_PACKAGE_RUNTIME_LIBS" != "0" ]; then
    package_runtime_libs
fi
