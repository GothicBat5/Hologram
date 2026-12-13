# ---------------------------------------------------------------------------
# project_sse.s  --  x86-64 / System V ABI / GNU as (Intel syntax)
#
#   void holo_project_sse(const Vec4* in, Vec4* out,
#                         const float* mat4_colmajor, size_t n);
#
#   rdi = in    rsi = out    rdx = matrix (16 floats)    rcx = vertex count
#
# For every vertex v:   clip = M * v
#                       out  = (clip.xyz / clip.w, clip.w)
# i.e. a full perspective transform + divide, 4 vertices' worth of math
# per loop trip would be possible, but one-per-trip keeps it readable.
# The original clip-space w is preserved in out.w so the renderer can
# near-clip and depth-attenuate (holograms fade with distance).
    .intel_syntax noprefix
    .text
    .globl  holo_project_sse
    .type   holo_project_sse, @function

holo_project_sse:
    test    rcx, rcx
    jz      .Ldone

    # Keep the four matrix columns resident in registers for the whole batch.
    movups  xmm4, [rdx]             # column 0
    movups  xmm5, [rdx + 16]        # column 1
    movups  xmm6, [rdx + 32]        # column 2
    movups  xmm7, [rdx + 48]        # column 3

.Lloop:
    movups  xmm0, [rdi]             # xmm0 = (x, y, z, w)

    movaps  xmm1, xmm0
    movaps  xmm2, xmm0
    movaps  xmm3, xmm0
    shufps  xmm0, xmm0, 0x00        # splat x
    shufps  xmm1, xmm1, 0x55        # splat y
    shufps  xmm2, xmm2, 0xAA        # splat z
    shufps  xmm3, xmm3, 0xFF        # splat w

    mulps   xmm0, xmm4              # x * col0
    mulps   xmm1, xmm5              # y * col1
    mulps   xmm2, xmm6              # z * col2
    mulps   xmm3, xmm7              # w * col3
    addps   xmm0, xmm1
    addps   xmm2, xmm3
    addps   xmm0, xmm2              # xmm0 = clip-space (cx, cy, cz, cw)

    movaps  xmm1, xmm0
    shufps  xmm1, xmm1, 0xFF        # xmm1 = (cw, cw, cw, cw)
    divps   xmm0, xmm1              # (cx/cw, cy/cw, cz/cw, 1)

    # Put the original cw back into lane 3 -> (x', y', z', cw)
    movaps  xmm2, xmm0
    shufps  xmm2, xmm1, 0x0A        # xmm2 = (z', z', cw, cw)
    shufps  xmm0, xmm2, 0x84        # xmm0 = (x', y', z', cw)

    movups  [rsi], xmm0

    add     rdi, 16
    add     rsi, 16
    dec     rcx
    jnz     .Lloop
.Ldone:
    ret

    .size   holo_project_sse, .-holo_project_sse
    .section .note.GNU-stack,"",@progbits
