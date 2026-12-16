# Packaging of Ladybird's CuBit programs, sourced by stage-browser.sh and
# stage-bundle.sh with port, repo and work set:
#   app_name PROGRAM            ladybird-<program>.app
#   manifest_for PROGRAM        its manifest (manifests/<Program>.ccl, agent
#                               1's; net/request-check.ccl; or an interim one
#                               written into $interim_dir, which says so)
#   package ELF MANIFEST APP DIR
#                               DIR/APP: the ELF with the manifest's sections
#                               added after the link (procmgr reads them from
#                               the file; they are not loaded)
#   bundle_fonts DIR            DIR: the bundle's fonts, IBM Plex (CuBit's UI
#                               faces, OFL-1.1, from CuBit's Nix shell) with
#                               its license, and
#                               manifests/fonts.conf, which the getenv shim
#                               names as FONTCONFIG_FILE (install_root/fonts)
app_name() {
    case $1 in
        ladybird-*) echo "$1.app" ;;
        *) echo "ladybird-$(echo "$1" | tr '[:upper:]' '[:lower:]').app" ;;
    esac
}
manifest_for() {
    local program=$1 interim
    if [ -f "$port/manifests/$program.ccl" ]; then
        echo "$port/manifests/$program.ccl"
    elif [ "$program" = ladybird-request-check ]; then
        echo "$port/net/request-check.ccl"
    else
        mkdir -p "$interim_dir"
        interim=$interim_dir/$program.ccl
        # With compat's getenv shim, Ladybird's environment strings (ICU's
        # data path) are typed launch parameters: every Ladybird program's
        # one record (manifests/js.ccl), so that their identities match.
        parameters_type="" parameters_field=""
        if grep -q '^cubit:.*:getenv$' "$port/compat/wraps.txt" 2>/dev/null; then
            parameters_type='(type Ladybird_Parameters (record (icu_data String) (certificate String) (install_root String) (profile String) (time_zone String)))'
            parameters_field='  parameters => (Parameter_Signature.Declared "Ladybird_Parameters")'
        fi
        cat > "$interim" <<EOF
# INTERIM (scripts/package-lib.sh): Ladybird's $program until
# manifests/$program.ccl declares its IPC, spawn and grants (agent 1).
# Enough to load and run its start-up, not to serve as a browser process.
$parameters_type
(Executable_Manifest
  identity => "org.ladybird.$(echo "$program" | tr '[:upper:]' '[:lower:]')"
  version => "2026.50.2"
  requests => [(service "filesystem" "filesystem") (service "logstore" "logstore")]
  optional => ["logstore"]
$parameters_field
  outlets => [
    (Outlet "unix.stdout" Element.Text pages => 4)
    (Outlet "unix.stderr" Element.Text pages => 4)]
  descriptors => [(Descriptor 1 "unix.stdout") (Descriptor 2 "unix.stderr")])
EOF
        echo "$interim"
    fi
}
# Each ELF with its manifest's sections added after the link (procmgr reads
# them from the file; they are not loaded), as build-js.sh packages js.
package() {
    local elf=$1 manifest=$2 app=$3 out_dir=$4 section
    local objects=$work/manifest-objects-browser
    mkdir -p "$objects"
    "$repo/userspace/ccl/build/manifest/ccl-manifest" \
        "$repo/userspace/ccl/catalogs/native-runtime-services.ccl" "$manifest" \
        --schema "$repo/userspace/ccl/interfaces/executable-manifest.ccl" > "$objects/$app.S"
    as --64 "$objects/$app.S" -o "$objects/$app.o"
    cp "$elf" "$out_dir/$app.tmp"
    for section in $(readelf -SW "$objects/$app.o" | grep -o '\.cubit\.[a-z_.]*' | sort -u); do
        objcopy --dump-section "$section=$objects/$app$section.bin" "$objects/$app.o"
        objcopy --add-section "$section=$objects/$app$section.bin" "$out_dir/$app.tmp"
    done
    mv "$out_dir/$app.tmp" "$out_dir/$app"
}
# The bundle's faces: sans-serif, serif and monospace, each regular, bold,
# italic and bold italic; and fontconfig's configuration naming only them
# (and Ladybird's own share/Lagom/fonts).
# Provenance: IBM Plex, unmodified, SIL Open Font License 1.1, copied from
# the pinned Nix `ibm-plex` package of CuBit's Nix shell (the directory of
# $IBM_PLEX_SANS_FONT, CuBit's flake.nix), the package CuBit's own UI faces
# come from. Its OFL notice goes beside them (OFL.txt, from CuBit's
# userspace/lib/ui/licenses/IBM_PLEX_OFL.txt, $repo).
bundle_fonts() {
    local into=$1 face plex
    plex=$(dirname "${IBM_PLEX_SANS_FONT:?IBM_PLEX_SANS_FONT (CuBit's Nix shell) names CuBit's UI face}")
    mkdir -p "$into"
    cp "$repo/userspace/lib/ui/licenses/IBM_PLEX_OFL.txt" "$into/OFL.txt"
    for face in IBMPlexSans-Regular IBMPlexSans-Bold IBMPlexSans-Italic IBMPlexSans-BoldItalic \
                IBMPlexSerif-Regular IBMPlexSerif-Bold IBMPlexSerif-Italic IBMPlexSerif-BoldItalic \
                IBMPlexMono-Regular IBMPlexMono-Bold IBMPlexMono-Italic IBMPlexMono-BoldItalic \
                IBMPlexSansJP-Regular IBMPlexSansSC-Regular IBMPlexSansTC-Regular \
                IBMPlexSansKR-Regular IBMPlexSansArabic-Regular IBMPlexSansHebrew-Regular \
                IBMPlexSansDevanagari-Regular IBMPlexSansThai-Regular IBMPlexMath-Regular; do
        cp "$plex/$face.ttf" "$into/"
    done
    cp "$port/manifests/fonts.conf" "$into/fonts.conf"
}
