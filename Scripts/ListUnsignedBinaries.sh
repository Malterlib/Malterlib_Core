#!/bin/bash
# Copyright © Unbroken AB
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Run once before the first signed manifest. MTool uses this list for checkouts without a manifest.
# Scan branches and tags on origin, including history retained by tags after a force push.
# Record file contents by SHA-256 digest and symbolic links by path and target.
# Git LFS pointers already contain the digest, so the bare clone needs no LFS downloads.

set -eo pipefail

if [[ $# == 0 ]]; then
	echo "usage: ListUnsignedBinaries.sh <repository>..." >&2
	exit 1
fi

TempDir=$(mktemp -d)
trap 'rm -rf "$TempDir"' EXIT

for Checkout in "$@"; do
	if ! [ -e "$Checkout/.git" ]; then
		echo "'$Checkout' is not the root of a repository" >&2
		exit 1
	fi

	Repository="$TempDir/repository.git"
	rm -rf "$Repository"
	git -C "$Checkout" clone --quiet --bare "$(git -C "$Checkout" remote get-url origin)" "$Repository"

	# Git quotes special characters in the path. Each raw record is ":<old mode> <mode> <old blob> <blob> <status>\t<path>".
	git -C "$Repository" log --branches --tags -m --root --no-renames --raw --no-abbrev --format= \
		| awk -F'\t' '{ split($1, Fields, " "); if (Fields[2] != "000000") print Fields[2] "\t" Fields[4] "\t" $2 }' \
		| sort -u \
		| while IFS=$'\t' read -r Mode Blob Path; do
			if [[ "$Mode" == 120000 ]]; then
				Target=$(git -C "$Repository" cat-file blob "$Blob")
				printf 'link %s -> %s\n' "$Path" "$Target"
				continue
			fi

			Digest=""
			if (( $(git -C "$Repository" cat-file -s "$Blob") < 1024 )); then
				Digest=$(git -C "$Repository" cat-file blob "$Blob" | awk '
					NR == 1 && $0 != "version https://git-lfs.github.com/spec/v1" { exit }
					/^oid sha256:[0-9a-f]+$/ { print substr($0, 12) }
				')
			fi
			if [[ "$Digest" == "" ]]; then
				Digest=$(git -C "$Repository" cat-file blob "$Blob" | openssl dgst -sha256 | sed 's/.*[ =]//')
			fi
			printf 'file %s\n' "$Digest"
		done
done | LC_ALL=C sort -u
