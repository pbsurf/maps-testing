// LD_PRELOAD shim for label tests: GL draw calls, clears and blits become no-ops, so frames cost no rasterization
//  (llvmpipe under Xvfb) while the app still runs its normal frame loop (tile building, label placement, fades).
//  Not for 3D terrain (labels use a GPU depth pass) or screenshots. Build:
//  gcc -O2 -shared -fPIC -o build/nodraw.so testing/labels/nodraw.c
typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;

void glClear(GLbitfield mask) {}
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {}
void glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei n) {}
void glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void* indices, GLsizei n) {}
void glBlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1,
    GLbitfield mask, GLenum filter) {}
