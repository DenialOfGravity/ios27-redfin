#!/bin/bash
# Generate and check A620 compiler fixtures against the host Mesa of build-mesa.sh.
#   phone/hmetal/mesa/gen-fixtures.sh OUTDIR        (MESA_SRC, MESA_BUILD in the environment: WORK/hmesa.env)
# For each tests/fixtures/a620/NAME_air.hpp that has a tools/kernels/NAME.ll: run the patched ir3_compiler
# (upstream tools/kernels.mk: out/host/ir3_compiler, ir3-dump.patch) on the kernel's bitcode with
#   --chip-id 0x06020000 -> OUTDIR/a620/NAME_air.hpp, namespace hakios::metal::kernels::a620
# and record any diff against the committed tests/fixtures/a620/NAME_air.hpp in OUTDIR/a620-diff.txt.
# Nothing in the git tree is written.
set -e
OUTD=${1:?outdir}
: "${MESA_SRC:?}" "${MESA_BUILD:?}"
cd "$(dirname "$0")/../upstream"
mkdir -p "$OUTD/a620"
M="make -s MESA=1 MESA_SRC=$MESA_SRC MESA_BUILD=$MESA_BUILD CHIP_ID=0x06020000"
$M out/host/ir3_compiler
: > "$OUTD/a620-diff.txt"; : > "$OUTD/refused.txt"
n=0 same=0
for f in tests/fixtures/a620/*_air.hpp; do
	name=$(basename "$f" _air.hpp)
	[ -f "tools/kernels/$name.ll" ] || continue
	$M "out/host/kernels/$name.bc"
	if ! out/host/ir3_compiler --chip-id 0x06020000 -o "$OUTD/a620/${name}_air.hpp" -s "tools/kernels/$name.ll" -n "${name}_air" \
			"out/host/kernels/$name.bc" > "$OUTD/a620/$name.listing" 2>&1; then
		echo "a620 $name: ir3_compiler failed: $(tail -1 "$OUTD/a620/$name.listing")" >> "$OUTD/refused.txt"
		rm -f "$OUTD/a620/${name}_air.hpp"
	fi
	[ -f "$OUTD/a620/${name}_air.hpp" ] && sed -i 's/^namespace hakios::metal::kernels {$/namespace hakios::metal::kernels::a620 {/' "$OUTD/a620/${name}_air.hpp"
	n=$((n + 1))
	if [ -f "$OUTD/a620/${name}_air.hpp" ] && cmp -s "$OUTD/a620/${name}_air.hpp" "$f"; then same=$((same + 1))
	else diff -u "$f" "$OUTD/a620/${name}_air.hpp" >> "$OUTD/a620-diff.txt" 2>&1 || true; fi
done
echo "gen-fixtures: $n kernels; a620: $(ls "$OUTD"/a620/*_air.hpp 2>/dev/null | wc -l) fixtures ($same of $n identical to committed); refused: $(wc -l < "$OUTD/refused.txt")"
