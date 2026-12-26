; scratch_u8_vs: a vertex function with an 8-bit local array whose stores are constant-offset
; and whose load index comes from a constant buffer [[buffer(0)]], matching QuartzCore's
; fixed_vert_* pattern: once KnownBuffer folds the index, only 8-bit promoteConstantScratch
; eliminates the stp/ldp spills to private memory (GPU-11).
;
; Hand-written, ours, MIT; only the shape of the metadata is Apple's convention.

source_filename = "scratch_u8_vs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define <{ <4 x float>, <4 x float> }> @scratch_u8_vs(<4 x float> %pos, ptr addrspace(2) %c) local_unnamed_addr {
entry:
  %arr = alloca [8 x i8], align 1
  %x = extractelement <4 x float> %pos, i32 0
  %xi = fptosi float %x to i32
  %b0 = trunc i32 %xi to i8
  %b1 = add i8 %b0, 1
  %b2 = add i8 %b0, 2
  %b3 = add i8 %b0, 3
  %p0 = getelementptr inbounds [8 x i8], ptr %arr, i32 0, i32 0
  %p1 = getelementptr inbounds [8 x i8], ptr %arr, i32 0, i32 1
  %p2 = getelementptr inbounds [8 x i8], ptr %arr, i32 0, i32 2
  %p3 = getelementptr inbounds [8 x i8], ptr %arr, i32 0, i32 3
  store i8 %b0, ptr %p0, align 1
  store i8 %b1, ptr %p1, align 1
  store i8 %b2, ptr %p2, align 1
  store i8 %b3, ptr %p3, align 1
  %idx = load i32, ptr addrspace(2) %c, align 4
  %k = and i32 %idx, 3
  %q = getelementptr inbounds [8 x i8], ptr %arr, i32 0, i32 %k
  %v8 = load i8, ptr %q, align 1
  %v32 = zext i8 %v8 to i32
  %vf = sitofp i32 %v32 to float
  %c0 = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %vf, i32 0
  %r0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %pos, 0
  %r1 = insertvalue <{ <4 x float>, <4 x float> }> %r0, <4 x float> %c0, 1
  ret <{ <4 x float>, <4 x float> }> %r1
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.vertex = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @scratch_u8_vs, !3, !6}
!3 = !{!4, !5}
!4 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{!"air.vertex_output", !"generated(5colorDv4_f)", !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!6 = !{!7, !8}
!7 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!8 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"uint4", !"air.arg_name", !"c"}
