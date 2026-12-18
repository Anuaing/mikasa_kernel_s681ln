// SPDX-License-Identifier: GPL-2.0-only
/* Minimal Android vendor-hook definition required by the Unisoc UFS driver. */
#define CREATE_TRACE_POINTS
#include <trace/hooks/vendor_hooks.h>
#include <trace/hooks/ufshcd.h>
#include <trace/hooks/ion.h>

EXPORT_TRACEPOINT_SYMBOL_GPL(android_vh_ufs_prepare_command);
EXPORT_TRACEPOINT_SYMBOL_GPL(android_vh_ion_buffer_release);
