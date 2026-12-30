#pragma once

// Only the analysis annotations used by the pinned DirectXMath headers.
// These carry no runtime semantics. Keep this directory off the Windows path.
#define _Analysis_assume_(condition) ((void)0)
#define _In_
#define _In_reads_(count)
#define _In_reads_bytes_(count)
#define _Out_
#define _Out_opt_
#define _Out_writes_(count)
#define _Out_writes_bytes_(count)
#define _Success_(condition)
#define _Use_decl_annotations_
