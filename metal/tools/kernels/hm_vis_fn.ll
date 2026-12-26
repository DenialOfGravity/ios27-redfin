; hm_vis_fn, a visible function (MTLLinkedFunctions): the LLVM IR a Metal compiler would emit for
;
;     [[visible]] float hm_vis_fn(float x) { return x * 2.0f; }
;
; GPU-09: the stage cache's manifest test links it into a stage that does not call it (the cache's name and the
; manifest carry the pipeline's linked functions whether or not a stage calls them).
;
; Hand-written, ours, MIT: nothing in it comes from Apple; only the SHAPE of the metadata is Apple's convention.

source_filename = "hm_vis_fn"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define float @hm_vis_fn(float %x) local_unnamed_addr {
  %y = fmul float %x, 2.000000e+00
  ret float %y
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.visible = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @hm_vis_fn, !3, !3}
!3 = !{}
