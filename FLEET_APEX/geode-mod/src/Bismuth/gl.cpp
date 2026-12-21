#define GLAD_API_CALL
#include "gl.hpp"

#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#endif

struct CastableFuncPtr {
    void* ptr;

    template <typename T>
    operator T() {
        return (T)ptr;
    }
};

static bool loaded = false;

inline void* glGetProcAddressRaw(const char* name) {
#if defined(GEODE_IS_ANDROID)
    return (void*)eglGetProcAddress(name);
#else
    return (void*)wglGetProcAddress(name);
#endif
}

inline CastableFuncPtr glGetProcAddress(const char* name) {
    return (CastableFuncPtr)glGetProcAddressRaw(name);
}

bool hasLoadedNewerOpenGLFunctions() {
    return loaded;
}

void loadNewerOpenGLFunctions() {
    glMultiDrawElementsIndirect = glGetProcAddress("glMultiDrawElementsIndirect");
    if (!glMultiDrawElementsIndirect)
        glMultiDrawElementsIndirect = glGetProcAddress("glMultiDrawElementsIndirectEXT");
    glMultiDrawArraysIndirect = glGetProcAddress("glMultiDrawArraysIndirect");
    if (!glMultiDrawArraysIndirect)
        glMultiDrawArraysIndirect = glGetProcAddress("glMultiDrawArraysIndirectEXT");
    glDispatchCompute = glGetProcAddress("glDispatchCompute");
    if (!glDispatchCompute)
        glDispatchCompute = glGetProcAddress("glDispatchComputeEXT");
    glSpecializeShader = glGetProcAddress("glSpecializeShader");
    glGetProgramResourceIndex = glGetProcAddress("glGetProgramResourceIndex");
    glShaderStorageBlockBinding = glGetProcAddress("glShaderStorageBlockBinding");

    glBindBufferBase = glGetProcAddress("glBindBufferBase");
    glBindBufferRange = glGetProcAddress("glBindBufferRange");
    glMapBufferRange = glGetProcAddress("glMapBufferRange");
    glFlushMappedBufferRange = glGetProcAddress("glFlushMappedBufferRange");
    glGetInteger64v = glGetProcAddress("glGetInteger64v");
    glGetUniformBlockIndex = glGetProcAddress("glGetUniformBlockIndex");
    glUniformBlockBinding = glGetProcAddress("glUniformBlockBinding");
    glUniform1ui = glGetProcAddress("glUniform1ui");
    glGenQueries = glGetProcAddress("glGenQueries");
    glDeleteQueries = glGetProcAddress("glDeleteQueries");
    glBeginQuery = glGetProcAddress("glBeginQuery");
    glEndQuery = glGetProcAddress("glEndQuery");
    glGetQueryObjecti64v = glGetProcAddress("glGetQueryObjecti64v");
    glMemoryBarrier = glGetProcAddress("glMemoryBarrier");

    loaded = true;
}

static int storedVAO;

void storeVAO() {
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &storedVAO);
}

void restoreVAO() {
    glBindVertexArray(storedVAO);
}
