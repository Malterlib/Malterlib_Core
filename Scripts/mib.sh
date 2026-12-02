#!/bin/bash
# Copyright © Unbroken AB
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"

set -e

if [[ "$MalterlibExecutable" == "" ]]; then
	source "$DIR/Detect.sh"
fi

ExtraOptions=""

export MalterlibProtectedEnvironment="MToolIsMalterlib;MalterlibProtectedEnvironment"

# The Swift runtime that system frameworks load into MTool would otherwise catch a crash with an interactive backtracer that
# waits on the terminal, so the command hangs instead of exiting
export SWIFT_BACKTRACE=enable=no

while true; do

	export MToolIsMalterlib="true"

	set +e
	(
		unset MToolDirectory
		unset MToolPath
		"$MalterlibExecutable" "$@" $ExtraOptions
	)
	MToolExit=$?
	set -e

	export MToolIsMalterlib="false"

	if [[ $MToolExit == 3 ]]; then
		ExtraOptions=
		echo mib tool potentially updated, running command again
		UpdateMTool
		continue
	elif [[ $MToolExit == 4 ]]; then
		echo mib tool potentially updated, running command again
		ExtraOptions="--reconcile-no-options"
		UpdateMTool
		continue
	fi

	exit $MToolExit
done
