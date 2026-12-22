#!/bin/bash

INDIR=$1
SOURCEDIR=$2
TARGET_DIR=$3
VERSION=$4


# releases are X.Y.Z; nightlies sort above the newest release tag and below the next release
# release_xt_ tags are 1.3.4 and earlier
TAG_PREFIX="(release_xt_|v)"
if [[ ${VERSION} =~ ^${TAG_PREFIX}?([0-9]+\.[0-9]+\.[0-9]+)$ ]]; then
    DEB_VERSION=${BASH_REMATCH[2]}
else
    BASE=${DEB_BASE_VERSION:-0.0.0}
    if ! [[ ${BASE} =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        echo "ERROR: DEB_BASE_VERSION '${BASE}' is not X.Y.Z"
        exit 1
    fi
    LAST_REL=$(git -C "${SOURCEDIR}" tag --list "release_xt_*" "v*" \
        | sed -nE "s/^${TAG_PREFIX}([0-9]+\.[0-9]+\.[0-9]+)$/\2/p" | sort -V | tail -n 1)
    COUNT=$(git -C "${SOURCEDIR}" rev-list --count HEAD || echo 0)
    DATE=$(TZ=UTC git -C "${SOURCEDIR}" log -1 --format=%cd --date=format-local:%Y%m%d || date -u +%Y%m%d)
    HASH=$(git -C "${SOURCEDIR}" rev-parse --short HEAD || echo nohash)
    if [[ $(git -C "${SOURCEDIR}" rev-parse --is-shallow-repository) == true ]]; then
        echo "WARNING: shallow clone; nightly deb versions will not order correctly"
    fi
    if [[ -z ${LAST_REL} ]] || dpkg --compare-versions "${BASE}" gt "${LAST_REL}"; then
        DEB_VERSION="${BASE}~nightly.${DATE}.${COUNT}.${HASH}"
    else
        DEB_VERSION="${LAST_REL}+nightly.${DATE}.${COUNT}.${HASH}"
    fi
fi
if ! [[ ${DEB_VERSION} =~ ^[0-9][A-Za-z0-9.+~]*$ ]]; then
    echo "ERROR: '${DEB_VERSION}' is not a valid deb version"
    exit 1
fi
echo "DEB VERSION is ${DEB_VERSION}"

# x64 keeps the name the download pages link to
DEB_ARCH=$(dpkg --print-architecture)
case ${DEB_ARCH} in
    amd64)
        FILE_ARCH=x64
        TAR_ARCH=x86_64
        ;;
    arm64)
        FILE_ARCH=aarch64
        TAR_ARCH=aarch64
        ;;
    *)
        FILE_ARCH=${DEB_ARCH}
        TAR_ARCH=${DEB_ARCH}
        ;;
esac

mkdir ./installer-tmp
pushd ./installer-tmp

# Names
SURGE_NAME=surge-xt
PACKAGE_NAME="$SURGE_NAME"

# locations

# Cleanup from failed prior runs
rm -rf ${PACKAGE_NAME} product
mkdir -p ${PACKAGE_NAME}/usr/lib/vst3
mkdir -p ${PACKAGE_NAME}/usr/lib/lv2
mkdir -p ${PACKAGE_NAME}/usr/lib/clap
mkdir -p ${PACKAGE_NAME}/usr/bin
mkdir -p ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/doc
mkdir -p ${PACKAGE_NAME}/DEBIAN
chmod -R 0755 ${PACKAGE_NAME}

touch ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/doc/changelog.Debian
DATE=`date --rfc-email`
MSG=`git log -n 1 --pretty="%s (git hash %H)"`
cat <<EOT > ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/doc/changelog.Debian
${PACKAGE_NAME} (${DEB_VERSION}) stable; urgency=medium

  * ${MSG}
  * For more details, see: https://github.com/surge-synthesizer/surge

 -- Surge Synthesizer Team <noreply@github.com>  ${DATE}
EOT
gzip -9 -n ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/doc/changelog.Debian

#copy data and vst plugins

cp ${SOURCEDIR}/LICENSE ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/doc/copyright
cp -r ${SOURCEDIR}/resources/data/* ${PACKAGE_NAME}/usr/share/${SURGE_NAME}/
cp -r ${SOURCEDIR}/scripts/installer_linux/assets/* ${PACKAGE_NAME}/usr/share

# Copy the VST3 bundle
cp -r "${INDIR}/Surge XT.vst3" ${PACKAGE_NAME}/usr/lib/vst3/
cp -r "${INDIR}/Surge XT Effects.vst3" ${PACKAGE_NAME}/usr/lib/vst3/
cp -r "${INDIR}/Surge XT" ${PACKAGE_NAME}/usr/bin/
cp -r "${INDIR}/surge-xt-cli" ${PACKAGE_NAME}/usr/bin/
cp -r "${INDIR}/Surge XT Effects" ${PACKAGE_NAME}/usr/bin/

# set permissions on shared libraries
find ${PACKAGE_NAME}/usr/lib/vst3/ -type f -iname "*.so" -exec chmod 0644 {} +

if [[ -f "${INDIR}/Surge XT.clap" ]]; then
  echo "Installing CLAP components"
  cp -r "${INDIR}/Surge XT.clap" ${PACKAGE_NAME}/usr/lib/clap/
  cp -r "${INDIR}/Surge XT Effects.clap" ${PACKAGE_NAME}/usr/lib/clap/
  find ${PACKAGE_NAME}/usr/lib/clap/ -type f -iname "*.so" -exec chmod 0644 {} +
fi

if [[ -d "${INDIR}/Surge XT.lv2" ]]; then
  cp -r "${INDIR}/Surge XT.lv2" ${PACKAGE_NAME}/usr/lib/lv2/
  cp -r "${INDIR}/Surge XT Effects.lv2" ${PACKAGE_NAME}/usr/lib/lv2/
  find ${PACKAGE_NAME}/usr/lib/lv2/ -type f -iname "*.so" -exec chmod 0644 {} +
fi

echo "----- LIBRARY CONTENTS (except resource) -----"
find ${PACKAGE_NAME}/usr/lib -print
find ${PACKAGE_NAME}/usr/bin -print

# linked libs, with version floors, read from the binaries themselves
SHLIBS=""
ELFS=()
while IFS= read -r -d '' f; do
    if [[ "$(head -c 4 "$f" | tr -d '\0')" == $'\x7f'ELF ]]; then
        ELFS+=(-e"$f")
    fi
done < <(find "${PACKAGE_NAME}/usr/lib" "${PACKAGE_NAME}/usr/bin" -type f -print0)

if command -v dpkg-shlibdeps > /dev/null && [[ ${#ELFS[@]} -gt 0 ]]; then
    # dpkg-shlibdeps wants a debian/control beside it
    mkdir -p debian
    touch debian/control
    SHLIBS=$(dpkg-shlibdeps -O "${ELFS[@]}" | sed -n 's/^shlibs:Depends=//p') || SHLIBS=""
    rm -rf debian
fi
if [[ -z "${SHLIBS}" ]]; then
    echo "WARNING: no dpkg-shlibdeps result; using a static Depends floor"
    SHLIBS="libc6 (>=2.35), libstdc++6 (>=12), libgcc-s1, libfontconfig1, libfreetype6, libasound2"
fi

# with only one name, some installers swap out the distro's own alsa package
SHLIBS=$(sed -E -e ':a' -e 's/(^|, *)libasound2(t64)?( *\([^)]*\))?(,|$)/\1libasound2t64\3 | libasound2\3\4/' -e 'ta' <<< "${SHLIBS}")

# juce dlopens these for the ui and fails without any of them
DEPENDS="${SHLIBS}"
for p in libx11-6 libxext6 libxcursor1 libxinerama1 libxrandr2; do
    if ! [[ ", ${DEPENDS}," =~ ,\ ${p}[\ ,] ]]; then
        DEPENDS="${DEPENDS}, ${p}"
    fi
done

cat <<EOT > ${PACKAGE_NAME}/DEBIAN/control
Source: ${PACKAGE_NAME}
Package: ${PACKAGE_NAME}
Version: $DEB_VERSION
Architecture: ${DEB_ARCH}
Maintainer: surgeteam <noreply@github.com>
Depends: ${DEPENDS}
Recommends: xdg-utils, libxss1, zenity | kdialog
Suggests: libjack-jackd2-0 | libjack0
Provides: vst-plugin
Section: sound
Priority: optional
Sndstation-Kind: clap-plugin
Description: Subtractive hybrid synthesizer virtual instrument
 Surge XT includes VST3 and CLAP instrument formats for use in compatible hosts and a standalone executable
EOT

cat ${PACKAGE_NAME}/DEBIAN/control

# build deb package
dpkg-deb --verbose --build ${PACKAGE_NAME} ${TARGET_DIR}/${PACKAGE_NAME}-linux-${FILE_ARCH}-${VERSION}.deb

# create a tarball of the {PACKAGE_NAME}/usr contents.
pigz="$(command -v pigz)"

pushd ${PACKAGE_NAME}/usr
    tar cf - ./* | "${pigz:-gzip}" > "${TARGET_DIR}/${PACKAGE_NAME}-linux-${TAR_ARCH}-${VERSION}.tar.gz"
popd


rm -rf ${PACKAGE_NAME}
popd

