#!/bin/bash
# Copyright © Unbroken AB
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Bash skips BASH_ENV when started in POSIX mode or invoked as sh. BASH_XTRACEFD requires Bash 4.1 or later.
# Each shell opens the trace file because a native Windows program can start Bash without passing on the file descriptor.

if [[ -n "${MalterlibBashTraceFile-}" ]] \
	&& (( BASH_VERSINFO[0] > 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] >= 1) )) \
	&& exec 77>>"$MalterlibBashTraceFile"
then
	BASH_XTRACEFD=77
	PS4='+ [$$] ${BASH_SOURCE[0]##*/}:${LINENO}: '
	trap ': "Exit status $?"' EXIT
	set -x
fi
