#include "Config.h"
#include "ConfigLimits.h"
#include "DBusBridge.h"
#include "FpsCapRamp.h"
#include "GpuEnv.h"
#include "SnowSimulation.h"
#include "Snowball.h"
#include "WeatherModifiers.h"
#include "WlrootsBridge.h"

#include "TestEnvGuard.h"

namespace {
// Process-wide RAII isolation: XDG state redirects + LINUX_SNOW_TEST_ISOLATION
// so test runs never touch the developer's real linux-snow config.
const TestEnvGuard g_testEnvGuard;
} // namespace

#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QSignalSpy>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

template <typename Fn>
Fn glProc(QOpenGLContext *ctx, const char *name)
{
    return reinterpret_cast<Fn>(ctx->getProcAddress(name));
}

struct GpuParticleRaw {
    float posVel[4];
    float phys[4];
    float style[4];
    float extra[4];
};

struct GpuSurfaceRaw {
    float rect[4];
    int meta[4];
};

struct SnowInstanceRaw {
    float posSizeRot[4];
    float style[4];
};

QString resolveShaderPath(const char *fileName)
{
    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    return QDir(thisFile.absolutePath())
        .absoluteFilePath(QStringLiteral("../resources/shaders/%1").arg(QLatin1String(fileName)));
}

// Shared offscreen GL 4.3 compute-shader harness used by the Wave B regression tests.
struct OffscreenComputeGl
{
    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlUniform4iFn = void (*)(GLint, GLint, GLint, GLint, GLint);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();
    using GlGenTexturesFn = void (*)(GLsizei, GLuint *);
    using GlBindTextureFn = void (*)(GLenum, GLuint);
    using GlTexStorage2DFn = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    using GlBindImageTextureFn = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);

    static constexpr GLenum kComputeShader = 0x91B9;
    static constexpr GLenum kCompileStatus = 0x8B81;
    static constexpr GLenum kLinkStatus = 0x8B82;

    QOpenGLContext ctx;
    QOffscreenSurface surface;
    bool current = false;
    // Set when init() fails while LINUX_SNOW_REQUIRE_COMPUTE is present, so tests
    // can turn their usual QSKIP into a hard QFAIL in CI.
    bool m_requiredFailure = false;

    GlCreateShaderFn pCreateShader = nullptr;
    GlShaderSourceFn pShaderSource = nullptr;
    GlCompileShaderFn pCompileShader = nullptr;
    GlGetShaderivFn pGetShaderiv = nullptr;
    GlGetShaderInfoLogFn pGetShaderInfoLog = nullptr;
    GlDeleteShaderFn pDeleteShader = nullptr;
    GlCreateProgramFn pCreateProgram = nullptr;
    GlAttachShaderFn pAttachShader = nullptr;
    GlLinkProgramFn pLinkProgram = nullptr;
    GlGetProgramivFn pGetProgramiv = nullptr;
    GlGetProgramInfoLogFn pGetProgramInfoLog = nullptr;
    GlDeleteProgramFn pDeleteProgram = nullptr;
    GlUseProgramFn pUseProgram = nullptr;
    GlGetUniformLocationFn pGetUniformLocation = nullptr;
    GlUniform1iFn pUniform1i = nullptr;
    GlUniform1uiFn pUniform1ui = nullptr;
    GlUniform1fFn pUniform1f = nullptr;
    GlUniform2fFn pUniform2f = nullptr;
    GlUniform4iFn pUniform4i = nullptr;
    GlGenBuffersFn pGenBuffers = nullptr;
    GlBindBufferFn pBindBuffer = nullptr;
    GlBufferDataFn pBufferData = nullptr;
    GlBindBufferBaseFn pBindBufferBase = nullptr;
    GlGetBufferSubDataFn pGetBufferSubData = nullptr;
    GlDeleteBuffersFn pDeleteBuffers = nullptr;
    GlDispatchComputeFn pDispatchCompute = nullptr;
    GlMemoryBarrierFn pMemoryBarrier = nullptr;
    GlFinishFn pFinish = nullptr;
    GlGetErrorFn pGetError = nullptr;
    GlGenTexturesFn pGenTextures = nullptr;
    GlBindTextureFn pBindTexture = nullptr;
    GlTexStorage2DFn pTexStorage2D = nullptr;
    GlBindImageTextureFn pBindImageTexture = nullptr;
    GlDeleteTexturesFn pDeleteTextures = nullptr;

    ~OffscreenComputeGl()
    {
        if (current) {
            ctx.doneCurrent();
        }
    }

    bool requiredFailure() const { return m_requiredFailure; }

    bool failInit()
    {
        m_requiredFailure = qEnvironmentVariableIsSet("LINUX_SNOW_REQUIRE_COMPUTE");
        return false;
    }

    bool init()
    {
        m_requiredFailure = false;
        QSurfaceFormat fmt;
        fmt.setVersion(4, 3);
        fmt.setProfile(QSurfaceFormat::CoreProfile);
        fmt.setRenderableType(QSurfaceFormat::OpenGL);
        ctx.setFormat(fmt);
        if (!ctx.create()) {
            return failInit();
        }
        const QSurfaceFormat actualFmt = ctx.format();
        if (actualFmt.majorVersion() < 4 ||
            (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
            return failInit();
        }
        surface.setFormat(actualFmt);
        surface.create();
        if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
            return failInit();
        }
        current = true;

        pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
        pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
        pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
        pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
        pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
        pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
        pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
        pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
        pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
        pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
        pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
        pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
        pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
        pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
        pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
        pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
        pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
        pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
        pUniform4i = glProc<GlUniform4iFn>(&ctx, "glUniform4i");
        pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
        pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
        pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
        pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
        pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
        pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
        pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
        pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
        pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
        pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");
        pGenTextures = glProc<GlGenTexturesFn>(&ctx, "glGenTextures");
        pBindTexture = glProc<GlBindTextureFn>(&ctx, "glBindTexture");
        pTexStorage2D = glProc<GlTexStorage2DFn>(&ctx, "glTexStorage2D");
        pBindImageTexture = glProc<GlBindImageTextureFn>(&ctx, "glBindImageTexture");
        pDeleteTextures = glProc<GlDeleteTexturesFn>(&ctx, "glDeleteTextures");

        const bool ok = pCreateShader && pShaderSource && pCompileShader && pGetShaderiv &&
                        pGetShaderInfoLog && pDeleteShader && pCreateProgram && pAttachShader &&
                        pLinkProgram && pGetProgramiv && pGetProgramInfoLog && pDeleteProgram &&
                        pUseProgram && pGetUniformLocation && pUniform1i && pUniform1ui &&
                        pUniform1f && pUniform2f && pGenBuffers && pBindBuffer && pBufferData &&
                        pBindBufferBase && pGetBufferSubData && pDeleteBuffers && pDispatchCompute &&
                        pMemoryBarrier && pFinish && pGetError && pGenTextures && pBindTexture &&
                        pTexStorage2D && pBindImageTexture && pDeleteTextures && pUniform4i;
        if (!ok) {
            ctx.doneCurrent();
            current = false;
            return failInit();
        }
        return true;
    }

    GLuint compileCompute(const QString &shaderPath, QByteArray &errorOut) const
    {
        QFile shaderFile(shaderPath);
        if (!shaderFile.open(QIODevice::ReadOnly)) {
            errorOut = QStringLiteral("Failed to open %1").arg(shaderPath).toUtf8();
            return 0;
        }
        const QByteArray source = shaderFile.readAll();
        const char *sourcePtr = source.constData();
        const GLuint shader = pCreateShader(kComputeShader);
        pShaderSource(shader, 1, &sourcePtr, nullptr);
        pCompileShader(shader);
        GLint status = 0;
        pGetShaderiv(shader, kCompileStatus, &status);
        if (status == 0) {
            char log[4096] = {};
            GLsizei len = 0;
            pGetShaderInfoLog(shader, sizeof(log), &len, log);
            errorOut = QStringLiteral("%1 compile failed: %2")
                           .arg(shaderPath, QString::fromLatin1(log, static_cast<int>(len)))
                           .toUtf8();
            pDeleteShader(shader);
            return 0;
        }
        const GLuint program = pCreateProgram();
        pAttachShader(program, shader);
        pLinkProgram(program);
        pDeleteShader(shader);
        pGetProgramiv(program, kLinkStatus, &status);
        if (status == 0) {
            char log[4096] = {};
            GLsizei len = 0;
            pGetProgramInfoLog(program, sizeof(log), &len, log);
            errorOut = QStringLiteral("%1 link failed: %2")
                           .arg(shaderPath, QString::fromLatin1(log, static_cast<int>(len)))
                           .toUtf8();
            pDeleteProgram(program);
            return 0;
        }
        return program;
    }
};

bool requireComputeEnvSet()
{
    return qEnvironmentVariableIsSet("LINUX_SNOW_REQUIRE_COMPUTE");
}

// Convert the longstanding "no headless GL" QSKIP into a hard failure when the
// environment demands compute/GL coverage (CI sets LINUX_SNOW_REQUIRE_COMPUTE=1).
#define REQUIRE_COMPUTE_OR_SKIP(requiredFailure)                                    \
    do {                                                                            \
        if (requiredFailure) {                                                      \
            QFAIL("GL 4.3 required by LINUX_SNOW_REQUIRE_COMPUTE but unavailable"); \
        }                                                                           \
        QSKIP("No headless GL 4.3 context");                                        \
    } while (0)

#define REQUIRE_RENDER_GL_OR_SKIP(requiredFailure)                                    \
    do {                                                                              \
        if (requiredFailure) {                                                        \
            QFAIL("OpenGL 3.3 required by LINUX_SNOW_REQUIRE_COMPUTE but unavailable"); \
        }                                                                             \
        QSKIP("No headless GL 3.3 context");                                          \
    } while (0)

// Plain offscreen GL 3.3 Core harness for render-pipeline smoke tests. The test
// binary only links Qt6::Gui/Test (not Qt6::OpenGL), so shader/program/FBO entry
// points mirror OffscreenComputeGl and are resolved from the context.
struct OffscreenRenderGl
{
    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlUniform3fFn = void (*)(GLint, GLfloat, GLfloat, GLfloat);
    using GlUniform4fFn = void (*)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
    using GlGenFramebuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindFramebufferFn = void (*)(GLenum, GLuint);
    using GlDeleteFramebuffersFn = void (*)(GLsizei, const GLuint *);
    using GlFramebufferTexture2DFn = void (*)(GLenum, GLenum, GLenum, GLuint, GLint);
    using GlCheckFramebufferStatusFn = GLenum (*)(GLenum);
    using GlGenTexturesFn = void (*)(GLsizei, GLuint *);
    using GlBindTextureFn = void (*)(GLenum, GLuint);
    using GlTexImage2DFn = void (*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    using GlTexParameteriFn = void (*)(GLenum, GLenum, GLint);
    using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);
    using GlViewportFn = void (*)(GLint, GLint, GLsizei, GLsizei);
    using GlClearColorFn = void (*)(GLfloat, GLfloat, GLfloat, GLfloat);
    using GlClearFn = void (*)(GLbitfield);
    using GlDisableFn = void (*)(GLenum);
    using GlReadPixelsFn = void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    using GlGenVertexArraysFn = void (*)(GLsizei, GLuint *);
    using GlBindVertexArrayFn = void (*)(GLuint);
    using GlDeleteVertexArraysFn = void (*)(GLsizei, const GLuint *);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlEnableVertexAttribArrayFn = void (*)(GLuint);
    using GlVertexAttribPointerFn = void (*)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
    using GlDrawArraysFn = void (*)(GLenum, GLint, GLsizei);
    using GlGetErrorFn = GLenum (*)();

    static constexpr GLenum kVertexShader = 0x8B31;
    static constexpr GLenum kFragmentShader = 0x8B30;
    static constexpr GLenum kCompileStatus = 0x8B81;
    static constexpr GLenum kLinkStatus = 0x8B82;

    QOpenGLContext ctx;
    QOffscreenSurface surface;
    bool current = false;
    bool m_requiredFailure = false;

    GlCreateShaderFn pCreateShader = nullptr;
    GlShaderSourceFn pShaderSource = nullptr;
    GlCompileShaderFn pCompileShader = nullptr;
    GlGetShaderivFn pGetShaderiv = nullptr;
    GlGetShaderInfoLogFn pGetShaderInfoLog = nullptr;
    GlDeleteShaderFn pDeleteShader = nullptr;
    GlCreateProgramFn pCreateProgram = nullptr;
    GlAttachShaderFn pAttachShader = nullptr;
    GlLinkProgramFn pLinkProgram = nullptr;
    GlGetProgramivFn pGetProgramiv = nullptr;
    GlGetProgramInfoLogFn pGetProgramInfoLog = nullptr;
    GlDeleteProgramFn pDeleteProgram = nullptr;
    GlUseProgramFn pUseProgram = nullptr;
    GlGetUniformLocationFn pGetUniformLocation = nullptr;
    GlUniform1iFn pUniform1i = nullptr;
    GlUniform1fFn pUniform1f = nullptr;
    GlUniform2fFn pUniform2f = nullptr;
    GlUniform3fFn pUniform3f = nullptr;
    GlUniform4fFn pUniform4f = nullptr;
    GlGenFramebuffersFn pGenFramebuffers = nullptr;
    GlBindFramebufferFn pBindFramebuffer = nullptr;
    GlDeleteFramebuffersFn pDeleteFramebuffers = nullptr;
    GlFramebufferTexture2DFn pFramebufferTexture2D = nullptr;
    GlCheckFramebufferStatusFn pCheckFramebufferStatus = nullptr;
    GlGenTexturesFn pGenTextures = nullptr;
    GlBindTextureFn pBindTexture = nullptr;
    GlTexImage2DFn pTexImage2D = nullptr;
    GlTexParameteriFn pTexParameteri = nullptr;
    GlDeleteTexturesFn pDeleteTextures = nullptr;
    GlViewportFn pViewport = nullptr;
    GlClearColorFn pClearColor = nullptr;
    GlClearFn pClear = nullptr;
    GlDisableFn pDisable = nullptr;
    GlReadPixelsFn pReadPixels = nullptr;
    GlGenVertexArraysFn pGenVertexArrays = nullptr;
    GlBindVertexArrayFn pBindVertexArray = nullptr;
    GlDeleteVertexArraysFn pDeleteVertexArrays = nullptr;
    GlGenBuffersFn pGenBuffers = nullptr;
    GlBindBufferFn pBindBuffer = nullptr;
    GlBufferDataFn pBufferData = nullptr;
    GlDeleteBuffersFn pDeleteBuffers = nullptr;
    GlEnableVertexAttribArrayFn pEnableVertexAttribArray = nullptr;
    GlVertexAttribPointerFn pVertexAttribPointer = nullptr;
    GlDrawArraysFn pDrawArrays = nullptr;
    GlGetErrorFn pGetError = nullptr;

    ~OffscreenRenderGl()
    {
        if (current) {
            ctx.doneCurrent();
        }
    }

    bool requiredFailure() const { return m_requiredFailure; }

    bool failInit()
    {
        m_requiredFailure = qEnvironmentVariableIsSet("LINUX_SNOW_REQUIRE_COMPUTE");
        return false;
    }

    bool init()
    {
        m_requiredFailure = false;
        QSurfaceFormat fmt;
        fmt.setVersion(3, 3);
        fmt.setProfile(QSurfaceFormat::CoreProfile);
        fmt.setRenderableType(QSurfaceFormat::OpenGL);
        ctx.setFormat(fmt);
        if (!ctx.create()) {
            return failInit();
        }
        const QSurfaceFormat actualFmt = ctx.format();
        if (actualFmt.majorVersion() < 3 ||
            (actualFmt.majorVersion() == 3 && actualFmt.minorVersion() < 3)) {
            return failInit();
        }
        surface.setFormat(actualFmt);
        surface.create();
        if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
            return failInit();
        }
        current = true;

        pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
        pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
        pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
        pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
        pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
        pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
        pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
        pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
        pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
        pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
        pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
        pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
        pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
        pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
        pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
        pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
        pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
        pUniform3f = glProc<GlUniform3fFn>(&ctx, "glUniform3f");
        pUniform4f = glProc<GlUniform4fFn>(&ctx, "glUniform4f");
        pGenFramebuffers = glProc<GlGenFramebuffersFn>(&ctx, "glGenFramebuffers");
        pBindFramebuffer = glProc<GlBindFramebufferFn>(&ctx, "glBindFramebuffer");
        pDeleteFramebuffers = glProc<GlDeleteFramebuffersFn>(&ctx, "glDeleteFramebuffers");
        pFramebufferTexture2D = glProc<GlFramebufferTexture2DFn>(&ctx, "glFramebufferTexture2D");
        pCheckFramebufferStatus = glProc<GlCheckFramebufferStatusFn>(&ctx, "glCheckFramebufferStatus");
        pGenTextures = glProc<GlGenTexturesFn>(&ctx, "glGenTextures");
        pBindTexture = glProc<GlBindTextureFn>(&ctx, "glBindTexture");
        pTexImage2D = glProc<GlTexImage2DFn>(&ctx, "glTexImage2D");
        pTexParameteri = glProc<GlTexParameteriFn>(&ctx, "glTexParameteri");
        pDeleteTextures = glProc<GlDeleteTexturesFn>(&ctx, "glDeleteTextures");
        pViewport = glProc<GlViewportFn>(&ctx, "glViewport");
        pClearColor = glProc<GlClearColorFn>(&ctx, "glClearColor");
        pClear = glProc<GlClearFn>(&ctx, "glClear");
        pDisable = glProc<GlDisableFn>(&ctx, "glDisable");
        pReadPixels = glProc<GlReadPixelsFn>(&ctx, "glReadPixels");
        pGenVertexArrays = glProc<GlGenVertexArraysFn>(&ctx, "glGenVertexArrays");
        pBindVertexArray = glProc<GlBindVertexArrayFn>(&ctx, "glBindVertexArray");
        pDeleteVertexArrays = glProc<GlDeleteVertexArraysFn>(&ctx, "glDeleteVertexArrays");
        pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
        pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
        pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
        pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
        pEnableVertexAttribArray = glProc<GlEnableVertexAttribArrayFn>(&ctx, "glEnableVertexAttribArray");
        pVertexAttribPointer = glProc<GlVertexAttribPointerFn>(&ctx, "glVertexAttribPointer");
        pDrawArrays = glProc<GlDrawArraysFn>(&ctx, "glDrawArrays");
        pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");

        const bool ok = pCreateShader && pShaderSource && pCompileShader && pGetShaderiv &&
                        pGetShaderInfoLog && pDeleteShader && pCreateProgram && pAttachShader &&
                        pLinkProgram && pGetProgramiv && pGetProgramInfoLog && pDeleteProgram &&
                        pUseProgram && pGetUniformLocation && pUniform1i && pUniform1f &&
                        pUniform2f && pUniform3f && pUniform4f && pGenFramebuffers &&
                        pBindFramebuffer && pDeleteFramebuffers && pFramebufferTexture2D &&
                        pCheckFramebufferStatus && pGenTextures && pBindTexture && pTexImage2D &&
                        pTexParameteri && pDeleteTextures && pViewport && pClearColor && pClear &&
                        pDisable && pReadPixels && pGenVertexArrays && pBindVertexArray &&
                        pDeleteVertexArrays && pGenBuffers && pBindBuffer && pBufferData &&
                        pDeleteBuffers && pEnableVertexAttribArray && pVertexAttribPointer &&
                        pDrawArrays && pGetError;
        if (!ok) {
            ctx.doneCurrent();
            current = false;
            return failInit();
        }
        return true;
    }

    GLuint compileProgramFile(const QString &vertPath, const QString &fragPath,
                              QByteArray &errorOut) const
    {
        auto readFile = [](const QString &path, QByteArray &out) -> bool {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                out.clear();
                return false;
            }
            out = file.readAll();
            return true;
        };
        QByteArray vertSource;
        QByteArray fragSource;
        if (!readFile(vertPath, vertSource)) {
            errorOut = QStringLiteral("Failed to open %1").arg(vertPath).toUtf8();
            return 0;
        }
        if (!readFile(fragPath, fragSource)) {
            errorOut = QStringLiteral("Failed to open %1").arg(fragPath).toUtf8();
            return 0;
        }

        auto compileStage = [&](GLenum stage, const QByteArray &source,
                                const QString &path) -> GLuint {
            const GLuint shader = pCreateShader(stage);
            const char *sourcePtr = source.constData();
            const GLsizei sourceLen = static_cast<GLsizei>(source.size());
            pShaderSource(shader, 1, &sourcePtr, &sourceLen);
            pCompileShader(shader);
            GLint status = 0;
            pGetShaderiv(shader, kCompileStatus, &status);
            if (status == 0) {
                char log[8192] = {};
                GLsizei len = 0;
                pGetShaderInfoLog(shader, sizeof(log), &len, log);
                errorOut = QStringLiteral("%1 compile failed: %2")
                               .arg(path, QString::fromLatin1(log, static_cast<int>(len)))
                               .toUtf8();
                pDeleteShader(shader);
                return 0;
            }
            return shader;
        };

        const GLuint vertexShader = compileStage(kVertexShader, vertSource, vertPath);
        if (!vertexShader) {
            return 0;
        }
        const GLuint fragmentShader = compileStage(kFragmentShader, fragSource, fragPath);
        if (!fragmentShader) {
            pDeleteShader(vertexShader);
            return 0;
        }
        const GLuint program = pCreateProgram();
        pAttachShader(program, vertexShader);
        pAttachShader(program, fragmentShader);
        pLinkProgram(program);
        pDeleteShader(vertexShader);
        pDeleteShader(fragmentShader);
        GLint status = 0;
        pGetProgramiv(program, kLinkStatus, &status);
        if (status == 0) {
            char log[8192] = {};
            GLsizei len = 0;
            pGetProgramInfoLog(program, sizeof(log), &len, log);
            errorOut = QStringLiteral("%1 + %2 link failed: %3")
                           .arg(vertPath, fragPath,
                                QString::fromLatin1(log, static_cast<int>(len)))
                           .toUtf8();
            pDeleteProgram(program);
            return 0;
        }
        return program;
    }
};

struct RenderGlObjectGuard
{
    OffscreenRenderGl *gl = nullptr;
    std::vector<GLuint> programs;
    std::vector<GLuint> vaos;
    std::vector<GLuint> buffers;
    std::vector<GLuint> fbos;
    std::vector<GLuint> textures;

    ~RenderGlObjectGuard()
    {
        if (!gl) {
            return;
        }
        for (GLuint program : programs) {
            if (program) {
                gl->pDeleteProgram(program);
            }
        }
        for (GLuint vao : vaos) {
            if (vao) {
                gl->pDeleteVertexArrays(1, &vao);
            }
        }
        for (GLuint buffer : buffers) {
            if (buffer) {
                gl->pDeleteBuffers(1, &buffer);
            }
        }
        for (GLuint fbo : fbos) {
            if (fbo) {
                gl->pDeleteFramebuffers(1, &fbo);
            }
        }
        for (GLuint texture : textures) {
            if (texture) {
                gl->pDeleteTextures(1, &texture);
            }
        }
    }
};
} // namespace

class TestLinuxSnow : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testConfigClampAndRoundtrip();
    void testSeasonalScheduleWindow();
    void testDBusBridgeJsonAndControls();
    void testSimulationPhysicsAndDeltaTime();
    void testSimulationOcclusionAndAccumulationClamp();
    void testAccumulationGrowsAndCursorString();
    void testDockSnapAndIdleCursorCap();
    void testWindModesAndManualGust();
    void testWindowShakeAvalancheAndIcicles();
    void testShakeClumpsDropToGroundWithoutFading();
    void testComputeShakeAndFastPathDrag();
    void testWindowSnowSurvivesSlowRebuild();
    void testPausedStartupSeedsInstances();
    void testGiftDropsAndCustomPresets();
    void testGiftClickToggleAndAirborneClick();
    void testSleighTrailDoesNotWrapAcrossScreen();
    void testUpwardWindowDragScoopsSnow();
    void testWindowSnowDisableAndAutoGustToggle();
    void testCompactDbusAndWlrootsParsers();
    void testWlrootsParsingAndFiltering();
    void testWlrootsBridgeStaleStateAndReconnect();
    void testDimmingConfigGustDriftAndHorizontalShedding();
    void testHybridGpuEnvironmentSelection();
    void testIdleMonitorConfigAndTopExposedSpans();
    void testShakeClumpSizeMatchesAccumulatedDepth();
    void testTitlebarButtonDetectionAndReserves();
    void testDBusPayloadLimits();
    void testSimulationFrameRateIndependence();
    void testFpsCapRamp();
    void testComputePathSubstepParity();
    void testWindowPileParity();
    void testComputeWindowDepositParity();
    void testCursorShoveTrenchAndConservation();
    void testComputeCursorShoveParity();
    void testConfigV12FeatureKeysRoundtrip();
    void testConfigV11ToV12Migration();
    void testConfigV13FeatureKeysRoundtrip();
    void testConfigV12ToV13Migration();
    void testAccumulationGainScalesCpuDeposits();
    void testWindowPileHeightLimitHonored();
    void testAutoGustScheduleDefaultsAndStrength();
    void testAccumulationPersistenceRoundtrip();
    void testAccumulationPersistenceLimitsAndMatching();
    void testPersistedWindowSnowNotFlushedToBottom();
    void testWindowGustRetentionConfigRoundtrip();
    void testWindowGustRetentionDefaultGustParity();
    void testWindowGustRetentionZeroVsOne();
    void testComputeWindowGustRetentionParity();
    void testWindowSlideResizeMassConservation();
    void testWindowSlideClumpCountCap();
    void testWindowSlideDisabledProducesNoClumps();
    void testComputeWindowSlideParity();
    void testWindowSlideBufferedOverflowThreshold();
    void testWindowSlideEdgeAlignedAndMovedSpawn();
    void testWindowSlideClumpCapAllCapBounded();
    void testClumpLandingKernelWideSpread();
    void testClumpPassThroughSaturatedWindow();
    void testClumpEdgeOverhangConservation();
    void testClumpTerminatesOnSaturatedBottom();
    void testWindowSlideDisabledBuffersStayEmpty();
    void testWeatherModifierComposition();
    void testActiveParticleCursorNoPoolRebuild();
    void testSnowballBallisticIntegration();
    void testSnowballCraterMassConservation();
    void testSnowballArmCooldownAndTimeout();
    void testSnowballRightClickDisarm();
    void testSnowballZeroClickInterceptionWhenDisabledOrDisarmed();
    void testPresetMergePreservesCustomAccentColor();
    void testPresetMergePreservesAllNonPresetFields();
    void testPresetMergeCrossPresetNoLeak();
    void testPresetMergePreservesPreviouslyDroppedFields();
    void testCustomPresetOverlaySemantics();
    void testSnowballComputeAndHorizontalDragParity();
    void testConfigLimitsMatchHistoricalBounds();
    void testShippedDefaultsPinned();
    void testSnowballSharedLaunchMath();
    void testSnowballPointerCancelStateMachine();
    void testSnowballPreviewArcParityAndWind();
    void testComputeUpwardDragScoop();
    void testWindowResizeWideningAndShrinkConservation();
    void testWindowDragShedSlideDisabledToTaskbar();
    void testDepositShareConservationCpu();
    void testComputeOccludedWindowDepositParity();
    void testComputeBottomRowRelaxParity();
    void testComputePass0BottomRowNoClamp();
    void testComputeResamplePass2Conservation();
    void testVanishedWindowFlushesParkedBuffers();
    void testGpuDepositRowFidelityAcrossQueueOverflow();
    void testComputeToCpuHandoffPreservesHeightsDepositsTail();
    void testComputeClippedEdgeLossEmission();
    void testPausedAccumDoesNotAdvanceMeltOrDrift();
    void testCarveCraterClearsHasSnowWhenEmpty();
    void testComputeModeIcicleGateTreatsWindowAsSnowy();
    void testShaderProgramsCompileAndRender();
};

void TestLinuxSnow::testConfigClampAndRoundtrip()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig cfg;
    cfg.flakeDensity = 99999;
    cfg.flakeScale = 5.0f;
    cfg.snowflakeStyle = 9;
    cfg.icicleScale = 9.0f;
    cfg.lightsScale = 0.1f;
    cfg.sleighScale = 9.0f;
    cfg.snowmanCorner = 7;
    cfg.overlayBrightness = 0.05f;
    cfg.fallSpeed = 12.0f;
    cfg.windStrength = -2.0f;
    cfg.parallaxDepth = 5.0f;
    cfg.mouseRepulsionRadius = 5.0f;
    cfg.mouseRepulsionForce = 9000.0f;
    cfg.accumulationHeightLimit = 250.0f;
    cfg.taskbarOffset = 999;
    cfg.meltRate = -1.0f;
    cfg.lightsTop = false;
    cfg.lightsBottom = true;
    cfg.lightsLeft = true;
    cfg.lightsRight = false;
    cfg.twinkleSpeed = 99.0f;
    cfg.cornerFrostOpacity = 1.5f;
    cfg.reindeerEnabled = false;
    cfg.reindeerIntervalSec = 2.0f;
    cfg.giftMaxCount = 99;
    cfg.giftScale = 9.0f;
    cfg.giftFallSpeed = 0.1f;
    cfg.giftClickEnabled = false;
    cfg.maxFps = 999;
    cfg.vsyncEnabled = false;
    cfg.computeShaderEnabled = true;
    cfg.perfDebugEnabled = true;
    cfg.behindWindows = true;
    cfg.decorPrimaryOnly = true;
    cfg.lightsWindEnabled = false;
    cfg.treeWindEnabled = false;
    cfg.snowmanWindEnabled = false;
    cfg.accentColorSync = false;
    cfg.customAccentColor = QStringLiteral("not-a-color");
    cfg.disabledMonitors = {QStringLiteral(" DP-1 "), QString(), QStringLiteral("DP-1"), QStringLiteral("HDMI-A-1")};
    cfg.cursorAccumulationEnabled = false;
    cfg.linkMeltToFallRate = true;
    cfg.clamp();

    QCOMPARE(cfg.flakeDensity, 4000);
    QCOMPARE(cfg.flakeScale, 2.5f);
    QCOMPARE(cfg.fallSpeed, 3.0f);
    QCOMPARE(cfg.windStrength, 0.0f);
    QCOMPARE(cfg.parallaxDepth, 2.0f);
    QCOMPARE(cfg.mouseRepulsionRadius, 20.0f);
    QCOMPARE(cfg.mouseRepulsionForce, 1200.0f);
    QCOMPARE(cfg.accumulationHeightLimit, 120.0f);
    QCOMPARE(cfg.taskbarOffset, 200);
    QCOMPARE(cfg.meltRate, 0.0f);
    QCOMPARE(cfg.twinkleSpeed, 8.0f);
    QCOMPARE(cfg.cornerFrostOpacity, 0.8f);
    QCOMPARE(cfg.reindeerIntervalSec, 10.0f);
    QCOMPARE(cfg.giftMaxCount, 8);
    QCOMPARE(cfg.giftScale, 2.5f);
    QCOMPARE(cfg.giftFallSpeed, 0.4f);
    QCOMPARE(cfg.maxFps, 240);
    QCOMPARE(cfg.customAccentColor, QStringLiteral("#3daee9"));

    cfg.customAccentColor = QStringLiteral("#A855F7");
    cfg.clamp();
    QCOMPARE(cfg.customAccentColor, QStringLiteral("#a855f7"));

    QVERIFY(cfg.save());
    const SnowConfig loaded = SnowConfig::load();
    QCOMPARE(loaded.flakeDensity, 4000);
    QCOMPARE(loaded.vsyncEnabled, false);
    QCOMPARE(loaded.computeShaderEnabled, true);
    QCOMPARE(loaded.perfDebugEnabled, true);
    QCOMPARE(loaded.accentColorSync, false);
    QCOMPARE(loaded.customAccentColor, QStringLiteral("#a855f7"));
    QCOMPARE(loaded.behindWindows, true);
    QCOMPARE(loaded.decorPrimaryOnly, true);
    QCOMPARE(loaded.lightsWindEnabled, false);
    QCOMPARE(loaded.treeWindEnabled, false);
    QCOMPARE(loaded.snowmanWindEnabled, false);
    QCOMPARE(loaded.disabledMonitors, (QStringList{QStringLiteral("DP-1"), QStringLiteral("HDMI-A-1")}));
    QCOMPARE(loaded.flakeScale, 2.5f);
    QCOMPARE(loaded.lightsTop, false);
    QCOMPARE(loaded.lightsBottom, true);
    QCOMPARE(loaded.lightsLeft, true);
    QCOMPARE(loaded.lightsRight, false);
    QCOMPARE(loaded.reindeerEnabled, false);
    QCOMPARE(loaded.taskbarOffset, 200);
    QCOMPARE(loaded.cursorAccumulationEnabled, false);
    QCOMPARE(loaded.linkMeltToFallRate, true);
    QCOMPARE(loaded.giftClickEnabled, false);

    // Legacy v1 config migration should auto-save the current configVersion
    {
        QFile f(SnowConfig::configFilePath());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(R"({"flakeDensity":900,"meltRate":0.5,"lightsEnabled":false})");
        f.close();

        const SnowConfig migrated = SnowConfig::load();
        QCOMPARE(migrated.flakeDensity, 900);
        QCOMPARE(migrated.meltRate, SnowConfig{}.meltRate); // v1 meltRate ignored in favor of current default
        QCOMPARE(migrated.lightsTop, false);

        QFile rf(SnowConfig::configFilePath());
        QVERIFY(rf.open(QIODevice::ReadOnly));
        const QJsonDocument mdoc = QJsonDocument::fromJson(rf.readAll());
        QCOMPARE(mdoc.object().value("configVersion").toInt(), SnowConfig::kConfigVersion);
    }

    {
        QFile fv5(SnowConfig::configFilePath());
        QVERIFY(fv5.open(QIODevice::WriteOnly | QIODevice::Truncate));
        fv5.write(R"({"configVersion":5,"flakeDensity":1200,"meltRate":0.045,"accumulationHeightLimit":18.0,"accentColorSync":false,"mouseRepulsionRadius":52.0,"mouseRepulsionForce":580.0})");
        fv5.close();
        const SnowConfig upgradedV5 = SnowConfig::load();
        QCOMPARE(upgradedV5.flakeDensity, 750);
        QCOMPARE(upgradedV5.meltRate, 0.012f);
        QCOMPARE(upgradedV5.accumulationHeightLimit, 24.0f);
        QCOMPARE(upgradedV5.accentColorSync, true);
        QCOMPARE(upgradedV5.mouseRepulsionRadius, 84.0f);
        QCOMPARE(upgradedV5.mouseRepulsionForce, 860.0f);
    }

    {
        QFile f2(SnowConfig::configFilePath());
        QVERIFY(f2.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f2.write(R"({"configVersion":4,"meltRate":0.09,"cornerFrostOpacity":0.22,"treeScale":1.0})");
        f2.close();
        const SnowConfig upgraded = SnowConfig::load();
        QCOMPARE(upgraded.meltRate, 0.09f);
        QCOMPARE(upgraded.cornerFrostOpacity, 0.22f);
        QCOMPARE(upgraded.treeScale, SnowConfig{}.treeScale);
    }

    {
        QFile f3(SnowConfig::configFilePath());
        QVERIFY(f3.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f3.write(R"({"configVersion":2,"meltRate":0.09,"cornerFrostOpacity":0.22})");
        f3.close();
        const SnowConfig upgradedV2 = SnowConfig::load();
        QCOMPARE(upgradedV2.meltRate, SnowConfig{}.meltRate);
        QCOMPARE(upgradedV2.cornerFrostOpacity, 0.12f);
    }

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnow::testDBusBridgeJsonAndControls()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy connSpy(&bridge, &DBusBridge::bridgeConnectedChanged);

    // Invalid JSON must not mark bridge traffic or emit windowsChanged
    bridge.updateWindowsJson(QStringLiteral("{not-an-array"));
    QCOMPARE(connSpy.count(), 0);
    QCOMPARE(winSpy.count(), 0);
    QVERIFY(!bridge.hasKWinBridgeTraffic());

    // Valid array with one tiny window (filtered) and two unsorted windows
    const QString json = QStringLiteral(R"([
        {"id":"tiny","x":0,"y":0,"w":20,"h":15,"stack":0},
        {"id":"top","x":300,"y":200,"w":500,"h":400,"stack":10},
        {"id":"bottom","x":100,"y":250,"w":600,"h":400,"stack":2}
    ])");
    bridge.updateWindowsJson(json);
    QCOMPARE(connSpy.count(), 1);
    QVERIFY(bridge.hasKWinBridgeTraffic());
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);

    const auto windows = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(windows.size(), 2);
    QCOMPARE(windows[0].id, QStringLiteral("bottom"));
    QCOMPARE(windows[1].id, QStringLiteral("top"));

    // Identical geometry after a move (forceResync / delta -> 0) must not emit spurious changes
    const QString movedJson = QStringLiteral(R"([
        {"id":"top","x":310,"y":200,"w":500,"h":400,"stack":10},
        {"id":"bottom","x":100,"y":250,"w":600,"h":400,"stack":2}
    ])");
    bridge.updateWindowsJson(movedJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto movedWin = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(movedWin[1].delta, QPointF(10.0, 0.0));
    QVERIFY(movedWin[1].hasPrevious);
    bridge.updateWindowsJson(movedJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);

    QSignalSpy pauseSpy(&bridge, &DBusBridge::togglePauseRequested);
    QSignalSpy setPauseSpy(&bridge, &DBusBridge::setPausedRequested);
    QSignalSpy clearSpy(&bridge, &DBusBridge::clearSnowRequested);
    QSignalSpy reindeerSpy(&bridge, &DBusBridge::triggerReindeerRequested);
    QSignalSpy settingsSpy(&bridge, &DBusBridge::openSettingsRequested);
    QSignalSpy quitSpy(&bridge, &DBusBridge::quitRequested);
    QSignalSpy activeRectSpy(&bridge, &DBusBridge::activeWindowRectChanged);

    bridge.togglePause();
    bridge.setPaused(true);
    bridge.clearSnow();
    bridge.triggerReindeer();
    bridge.openSettings();
    bridge.quit();
    bridge.updateActiveWindowRect(QStringLiteral("firefox"), true, 1920, 0, 1920, 1080);

    QCOMPARE(pauseSpy.count(), 1);
    QCOMPARE(setPauseSpy.count(), 1);
    QCOMPARE(setPauseSpy.at(0).at(0).toBool(), true);
    QCOMPARE(clearSpy.count(), 1);
    QCOMPARE(reindeerSpy.count(), 1);
    QCOMPARE(settingsSpy.count(), 1);
    QCOMPARE(quitSpy.count(), 1);
    QCOMPARE(activeRectSpy.count(), 1);
    QCOMPARE(activeRectSpy.at(0).at(2).toRectF(), QRectF(1920.0, 0.0, 1920.0, 1080.0));
}

void TestLinuxSnow::testSimulationPhysicsAndDeltaTime()
{
    SnowSimulation sim60;
    SnowSimulation sim240;
    const QRectF screen(0.0, 0.0, 1920.0, 1080.0);
    sim60.resize(screen);
    sim240.resize(screen);

    SnowConfig cfg;
    cfg.flakeDensity = 250;
    cfg.reindeerEnabled = true;
    sim60.applyConfig(cfg);
    sim240.applyConfig(cfg);

    QCOMPARE(static_cast<int>(sim60.instances().size()), 250);

    sim60.setCursorGlobal(QPointF(960.0, 540.0));
    sim240.setCursorGlobal(QPointF(960.0, 540.0));

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 600.0f;
    sleigh.globalY = 220.0f;

    for (int i = 0; i < 10; ++i) {
        sim60.step(0.016f, sleigh);
        for (int sub = 0; sub < 4; ++sub) {
            sim240.step(0.004f, sleigh);
        }
    }

    QVERIFY(std::abs(sim60.elapsedTime() - sim240.elapsedTime()) < 1e-4f);
    // Sleigh stardust particles should be appended beyond 250 snowflakes
    QVERIFY(sim60.instances().size() > 250);

    for (const SnowInstanceData &inst : sim60.instances()) {
        QVERIFY(std::isfinite(inst.x));
        QVERIFY(std::isfinite(inst.y));
        QVERIFY(std::isfinite(inst.alpha));
    }
}

void TestLinuxSnow::testSimulationOcclusionAndAccumulationClamp()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    WindowSurfaceInfo lower;
    lower.id = QStringLiteral("lower");
    lower.rect = QRectF(100.0, 300.0, 800.0, 500.0);
    lower.stackingOrder = 1;

    WindowSurfaceInfo upper;
    upper.id = QStringLiteral("upper");
    upper.rect = QRectF(400.0, 200.0, 300.0, 300.0);
    upper.stackingOrder = 2;

    sim.setWindowsGlobal({lower, upper});
    QCOMPARE(static_cast<int>(sim.surfaces().size()), 3); // bottom + 2 windows

    const AccumSurface &lowerSurf = sim.surfaces()[1];
    QCOMPARE(lowerSurf.id, QStringLiteral("lower"));

    // Bin at localX=200 (bin index ~50) is exposed; localX=550 (bin index ~225) is covered by upper
    const int exposedBin = (200 - 100) / SnowSimulation::kBinWidthPx;
    const int coveredBin = (550 - 100) / SnowSimulation::kBinWidthPx;
    const int rightExposedBin = (800 - 100) / SnowSimulation::kBinWidthPx;

    QCOMPARE(lowerSurf.visibility[exposedBin], 1.0f);
    QCOMPARE(lowerSurf.visibility[coveredBin], 0.0f);
    QCOMPARE(lowerSurf.visibility[rightExposedBin], 1.0f);

    // Partial bottom-edge occlusion: upper window (400..700, y 200..500) covers middle of bottom-edge y=800?
    // Move upper down to intersect lower's bottom edge y=800 -> lower should split into 2 exposed spans [100..400] & [700..900]
    upper.rect = QRectF(400.0, 400.0, 300.0, 450.0);
    sim.setWindowsGlobal({lower, upper});
    const AccumSurface &splitLower = sim.surfaces()[1];
    QVERIFY(splitLower.bottomVisible);
    QCOMPARE(static_cast<int>(splitLower.bottomExposedSpans.size()), 2);
    QCOMPARE(splitLower.bottomExposedSpans[0].x1, 100.0f);
    QCOMPARE(splitLower.bottomExposedSpans[0].x2, 400.0f);
    QCOMPARE(splitLower.bottomExposedSpans[1].x1, 700.0f);
    QCOMPARE(splitLower.bottomExposedSpans[1].x2, 900.0f);

    // Disable accumulation -> surfaces cleared
    SnowConfig cfg;
    cfg.accumulationHeightLimit = 0.0f;
    sim.applyConfig(cfg);
    for (const AccumSurface &s : sim.surfaces()) {
        for (float h : s.heights) {
            QCOMPARE(h, 0.0f);
        }
    }
}

void TestLinuxSnow::testAccumulationGrowsAndCursorString()
{
    DBusBridge bridge;
    QSignalSpy cursorSpy(&bridge, &DBusBridge::cursorMoved);
    bridge.updateCursorPos(QStringLiteral("500,325.5"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(cursorSpy.takeFirst().at(0).toPointF(), QPointF(500.0, 325.5));

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg; // default meltRate = 0.012f, windStrength = 1.0f
    sim.applyConfig(cfg);
    sim.setCursorGlobal(QPointF(960.0, 540.0));

    GlobalSleighState sleigh;
    // Simulate 20 seconds at 60Hz
    for (int f = 0; f < 1200; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.hasAnyAccumulatedSnow());
    float maxH = 0.0f;
    for (float h : sim.surfaces().at(0).heights) {
        maxH = std::max(maxH, h);
    }
    QVERIFY2(maxH > 0.5f, "Default snow accumulation should grow visibly above 0.5 px");
    QVERIFY2(maxH < 12.0f, "Default equilibrium should keep accumulation at a small level");
    QVERIFY(std::abs(sim.currentTimeWindBase()) > 1.0f);
}

void TestLinuxSnow::testDockSnapAndIdleCursorCap()
{
    DBusBridge bridge;
    QSignalSpy dockSpy(&bridge, &DBusBridge::docksChanged);
    bridge.updateDocksJson(QStringLiteral(R"([{"x":0,"y":1038,"w":1920,"h":42}])"));
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 1);
    const auto docks = dockSpy.takeFirst().at(0).value<QVector<QRectF>>();
    QCOMPARE(docks.size(), 1);

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.autoDetectTaskbar = true;
    sim.applyConfig(cfg);
    sim.setDocksGlobal(docks);
    QCOMPARE(sim.bottomSurfaceY(), 1044.0f);

    // Hold cursor still for > 15s -> no shield when still, and __cursor__ shelf activates after 15s
    sim.setCursorGlobal(QPointF(500.0, 400.0));
    bool active = true;
    float cx = 0.0f, cy = 0.0f, cvx = 0.0f, cvy = 0.0f;
    sim.queryCursorState(active, cx, cy, cvx, cvy);
    QVERIFY(!active);

    // Moving cursor activates snow deflection temporarily
    sim.setCursorGlobal(QPointF(540.0, 400.0));
    sim.queryCursorState(active, cx, cy, cvx, cvy);
    QVERIFY(active);

    GlobalSleighState sleigh;
    for (int f = 0; f < 960; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    bool hasCursorSurf = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            hasCursorSurf = true;
        }
    }
    QVERIFY(hasCursorSurf);

    // Moving cursor away removes __cursor__ shelf and sheds snow burst
    sim.setCursorGlobal(QPointF(620.0, 400.0));
    bool stillHasCursorSurf = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            stillHasCursorSurf = true;
        }
    }
    QVERIFY(!stillHasCursorSurf);

    // Disabling cursorAccumulationEnabled prevents __cursor__ shelf even after 16s still
    cfg.cursorAccumulationEnabled = false;
    sim.applyConfig(cfg);
    for (int f = 0; f < 960; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    bool disabledHasCursor = false;
    for (const AccumSurface &s : sim.surfaces()) {
        if (s.id == QStringLiteral("__cursor__")) {
            disabledHasCursor = true;
        }
    }
    QVERIFY(!disabledHasCursor);

    // Linked melt scales proportionally with flakeDensity * fallSpeed (normalized
    // against the CURRENT default density, whatever that ships as).
    cfg.flakeDensity = 300;
    cfg.fallSpeed = 1.0f;
    cfg.linkMeltToFallRate = true;
    sim.applyConfig(cfg);
    const float expectedLinkedMelt =
        (300.0f / static_cast<float>(SnowConfig{}.flakeDensity)) * sim.postGustMeltMultiplier();
    QVERIFY(std::abs(sim.effectiveMeltMultiplier() - expectedLinkedMelt) < 0.02f);
}

void TestLinuxSnow::testWindModesAndManualGust()
{
    DBusBridge bridge;
    QSignalSpy gustSpy(&bridge, &DBusBridge::triggerGustRequested);
    bridge.triggerGust();
    QCOMPARE(gustSpy.count(), 1);

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    GlobalSleighState sleigh;

    SnowConfig cfg;
    cfg.windStrength = 1.5f;
    cfg.windMode = 1; // Left -> Right
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.currentTimeWindBase() > 5.0f);

    cfg.windMode = 2; // Right -> Left
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.currentTimeWindBase() < -5.0f);

    cfg.windMode = 3; // Calm
    sim.applyConfig(cfg);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(std::abs(sim.currentTimeWindBase()) < 15.0f);

    cfg.windMode = 0;
    sim.applyConfig(cfg);
    sim.triggerGust();
    for (int f = 0; f < 30; ++f) {
        sim.step(0.05f, sleigh);
    }
    QVERIFY(sim.currentGustFactor() > 0.25f);
}

void TestLinuxSnow::testWindowShakeAvalancheAndIcicles()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.01f;
    cfg.iciclesEnabled = true;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("shakewin");
    win.rect = QRectF(400.0, 260.0, 600.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.topIcicleGrowth() > 0.05f);

    float maxBefore = 0.0f;
    QVERIFY(sim.surfaces().size() >= 2);
    for (float h : sim.surfaces()[1].heights) {
        maxBefore = std::max(maxBefore, h);
    }
    QVERIFY(maxBefore > 0.2f);
    QVERIFY(sim.surfaces()[1].icicleGrowth > 0.02f);

    // Smooth unidirectional drag (12 steps) + slow reversed drag after pause should carry snow without shedding
    for (int i = 1; i <= 12; ++i) {
        win.rect.moveLeft(400.0 + i * 24.0);
        sim.setWindowsGlobal({win});
    }
    for (int f = 0; f < 30; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    win.rect.moveLeft(640.0);
    sim.setWindowsGlobal({win});
    float maxAfterDrag = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxAfterDrag = std::max(maxAfterDrag, h);
    }
    QVERIFY(maxAfterDrag >= maxBefore * 0.75f);

    // Shake window horizontally rapidly -> should shed snow immediately
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? 540.0 : 320.0);
        sim.setWindowsGlobal({win});
    }

    float maxAfter = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxAfter = std::max(maxAfter, h);
    }
    QCOMPARE(maxAfter, 0.0f);
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.instances().size() > static_cast<size_t>(cfg.flakeDensity) + 10);

    cfg.iciclesEnabled = false;
    sim.applyConfig(cfg);
    const float growthBeforeDisable = sim.topIcicleGrowth();
    for (int f = 0; f < 180; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.topIcicleGrowth() < growthBeforeDisable);
    QCOMPARE(sim.topIcicleGrowth(), 0.0f);
}

void TestLinuxSnow::testShakeClumpsDropToGroundWithoutFading()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("ground-shake");
    win.rect = QRectF(400.0, 260.0, 600.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QCOMPARE(static_cast<int>(sim.surfaces().size()), 2);

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.surfaces()[1].hasSnow);

    // Rapid horizontal shake sheds the window snow.
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
        sim.setWindowsGlobal({win});
    }
    sim.step(1.0f / 60.0f, sleigh);

    const size_t flakeCount = static_cast<size_t>(cfg.flakeDensity);
    QVERIFY(sim.instances().size() > flakeCount + 10);

    // After 1 s the shed clumps must still be falling with constant alpha (no fade-out).
    for (int f = 0; f < 60; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.instances().size() >= flakeCount + 10);
    for (size_t i = flakeCount; i < sim.instances().size(); ++i) {
        QVERIFY2(sim.instances()[i].y > 420.0f, "Shake clumps should fall downward under gravity");
        QVERIFY2(sim.instances()[i].alpha > 0.85f,
                 "Shake clumps must keep constant opacity while airborne instead of fading out");
    }

    // Eventually every clump reaches the ground and is removed (deposited on the bottom surface).
    for (int f = 0; f < 360; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.instances().size(), flakeCount);
}

void TestLinuxSnow::testComputeShakeAndFastPathDrag()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    sim.setComputeMode(true);

    SnowConfig cfg;
    cfg.windowShakeAvalanche = true;
    sim.applyConfig(cfg);

    WindowSurfaceInfo w;
    w.id = QStringLiteral("gpuwin");
    w.rect = QRectF(300.0, 240.0, 500.0, 360.0);
    w.stackingOrder = 1;
    sim.setWindowsGlobal({w});
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);

    // Unidirectional drag hits fast-path and keeps GPU avalanche mask clean
    for (int i = 1; i <= 4; ++i) {
        w.rect.moveLeft(300.0 + i * 20.0);
        sim.setWindowsGlobal({w});
    }
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);
    QVERIFY(sim.surfaces().size() == 2);
    QCOMPARE(sim.surfaces()[1].localX, 380.0f);

    // Rapid shake reversal in compute mode triggers GPU avalanche bit for row 1
    for (int i = 0; i < 6; ++i) {
        w.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
        sim.setWindowsGlobal({w});
    }
    const uint32_t mask = sim.consumeGpuAvalancheMask();
    QVERIFY((mask & (1u << 1)) != 0u);
    QCOMPARE(sim.consumeGpuAvalancheMask(), 0u);

    // Compute-mode auxiliary clumps must also keep constant alpha while falling
    // and disappear only when they reach the ground (no mid-air fade-out).
    GlobalSleighState sleigh;
    sim.stepGpuAux(1.0f / 60.0f, sleigh);
    QVERIFY(!sim.sparkleInstances().empty());
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        QVERIFY2(inst.alpha > 0.85f, "Compute-path shake clumps must not fade in mid-air");
    }
    for (int f = 0; f < 60; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(!sim.sparkleInstances().empty());
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        QVERIFY(inst.y > 420.0f);
        QVERIFY(inst.alpha > 0.85f);
    }
    for (int f = 0; f < 360; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.sparkleInstances().size(), size_t(0));
}

void TestLinuxSnow::testWindowSnowSurvivesSlowRebuild()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo winA;
    winA.id = QStringLiteral("win-a");
    winA.rect = QRectF(300.0, 240.0, 600.0, 400.0);
    winA.stackingOrder = 1;
    sim.setWindowsGlobal({winA});

    GlobalSleighState sleigh;
    for (int f = 0; f < 600; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }

    QVERIFY(sim.surfaces().size() >= 2);
    QVERIFY(sim.surfaces()[1].hasSnow);
    float maxBefore = 0.0f;
    for (float h : sim.surfaces()[1].heights) {
        maxBefore = std::max(maxBefore, h);
    }
    QVERIFY(maxBefore > 0.2f);

    // Adding a second window forces the slow rebuild path; the existing surface is resampled and
    // must be marked hasSnow again so it continues to render and relax.
    WindowSurfaceInfo winB;
    winB.id = QStringLiteral("win-b");
    winB.rect = QRectF(1100.0, 480.0, 480.0, 300.0);
    winB.stackingOrder = 2;
    sim.setWindowsGlobal({winA, winB});

    bool foundA = false;
    bool foundB = false;
    for (const AccumSurface &surf : sim.surfaces()) {
        if (surf.id == QStringLiteral("win-a")) {
            foundA = true;
            float maxAfter = 0.0f;
            for (float h : surf.heights) {
                maxAfter = std::max(maxAfter, h);
            }
            QVERIFY(maxAfter > 0.2f);
            QVERIFY2(surf.hasSnow, "Resampled window surface must keep hasSnow set");
        } else if (surf.id == QStringLiteral("win-b")) {
            foundB = true;
            QVERIFY2(!surf.hasSnow, "Brand-new window surface should start without snow");
        }
    }
    QVERIFY(foundA);
    QVERIFY(foundB);
}

void TestLinuxSnow::testPausedStartupSeedsInstances()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    sim.applyConfig(cfg);

    // No step() has run yet (equivalent to launching with --paused).
    const auto &instances = sim.instances();
    QCOMPARE(static_cast<int>(instances.size()), 400);
    int visibleCount = 0;
    float minY = 1e9f;
    float maxY = -1e9f;
    for (const SnowInstanceData &inst : instances) {
        minY = std::min(minY, inst.y);
        maxY = std::max(maxY, inst.y);
        if (inst.alpha > 0.0f && inst.size > 0.0f) {
            ++visibleCount;
        }
    }
    QVERIFY2(minY < 200.0f && maxY > 800.0f,
             "Initial launch particles should be distributed across the full screen height");
    QVERIFY2(visibleCount > 300, "Initial instance buffer must contain spawned particles");
    QVERIFY2(sim.hasAnyAccumulatedSnow(),
             "Initial launch should seed light snow accumulation right away");

    // Rebuilding the pool while paused (e.g. density change) must also reseed instance data.
    cfg.flakeDensity = 250;
    sim.applyConfig(cfg);
    QCOMPARE(static_cast<int>(sim.instances().size()), 250);
    int visibleAfterRebuild = 0;
    float rebuildMinY = 1e9f;
    float rebuildMaxY = -1e9f;
    for (const SnowInstanceData &inst : sim.instances()) {
        rebuildMinY = std::min(rebuildMinY, inst.y);
        rebuildMaxY = std::max(rebuildMaxY, inst.y);
        if (inst.alpha > 0.0f && inst.size > 0.0f) {
            ++visibleAfterRebuild;
        }
    }
    QVERIFY2(rebuildMinY < 200.0f && rebuildMaxY > 800.0f,
             "Rebuilt startup pool should remain distributed across the full screen height");
    QVERIFY2(visibleAfterRebuild > 180, "Rebuilt pool must reseed the instance buffer");
}

void TestLinuxSnow::testGiftDropsAndCustomPresets()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = true;
    cfg.giftMaxCount = 6;
    cfg.giftScale = 1.25f;
    cfg.giftFallSpeed = 1.40f;
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 960.0f;
    sleigh.globalY = 180.0f;
    sleigh.flipX = false;

    sim.step(1.0f / 60.0f, sleigh);
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QVERIFY(!sim.giftDrops()[0].landed);
    QVERIFY(sim.giftDrops()[0].sizeScale >= 0.55f && sim.giftDrops()[0].sizeScale <= 1.70f);
    QVERIFY(sim.giftDrops()[0].style >= 0 && sim.giftDrops()[0].style <= 3);
    QVERIFY(sim.giftDrops()[0].ribbonStyle >= 0 && sim.giftDrops()[0].ribbonStyle <= 3);
    QVERIFY(!(sim.giftDrops()[0].style == 0 && sim.giftDrops()[0].ribbonStyle == 2));
    QVERIFY(!(sim.giftDrops()[0].style == 1 && sim.giftDrops()[0].ribbonStyle == 3));
    QVERIFY(!(sim.giftDrops()[0].style == 2 && sim.giftDrops()[0].ribbonStyle == 3));
    QVERIFY(!(sim.giftDrops()[0].style == 3 && sim.giftDrops()[0].ribbonStyle == 2));
    QVERIFY(sim.giftDrops()[0].chuteStyle >= 0 && sim.giftDrops()[0].chuteStyle <= 3);
    QVERIFY(sim.giftDrops()[0].chuteColor >= 0 && sim.giftDrops()[0].chuteColor <= 2);
    QVERIFY(sim.giftDrops()[0].y > sleigh.globalY + 35.0f);

    sleigh.active = false;
    bool landedSawSparkles = false;
    for (int f = 0; f < 750; ++f) {
        sim.step(1.0f / 30.0f, sleigh);
        if (!sim.giftDrops().empty() && sim.giftDrops()[0].landed && sim.giftDrops()[0].life > 1.5f &&
            sim.giftDrops()[0].life < 4.5f) {
            for (const SnowInstanceData &inst : sim.instances()) {
                if (inst.depth < -0.5f && inst.depth > -1.5f) {
                    landedSawSparkles = true;
                    break;
                }
            }
        }
    }
    // Landed gift keeps shimmering sparkles and then fades out after maxLife
    QVERIFY(landedSawSparkles);
    QVERIFY(sim.giftDrops().empty());

    // Clicking an active gift requires cursor moving near it (stays unmapped when idle or absent)
    sleigh.active = true;
    sim.step(1.0f / 60.0f, sleigh);
    sleigh.active = false;
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QRectF hitRect;
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    sim.setCursorGlobal(QPointF(sim.giftDrops()[0].x - 12.0f, sim.giftDrops()[0].y - 12.0f));
    sim.setCursorGlobal(QPointF(sim.giftDrops()[0].x, sim.giftDrops()[0].y - 12.0f));
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    int hoveredIdx = -1;
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect, &hoveredIdx));
    QCOMPARE(hoveredIdx, 0);
    for (int f = 0; f < 90; ++f) {
        sim.stepGpuAux(1.0f / 30.0f, sleigh);
    }
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    const GiftDrop &movedGift = sim.giftDrops()[0];
    sim.setCursorGlobal(QPointF(movedGift.x, movedGift.y - 12.0f));
    QVERIFY(sim.triggerGiftClick(movedGift.x, movedGift.y - 12.0f, cfg.giftScale));
    QVERIFY(sim.giftDrops()[0].opening);
    for (int f = 0; f < 25; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.giftDrops().empty());
    QVERIFY(sim.sparkleInstances().size() <= 260);
    bool hasConfetti = false;
    bool hasStarSparks = false;
    for (const SnowInstanceData &inst : sim.sparkleInstances()) {
        if (inst.depth < -1.5f) hasConfetti = true;
        else if (inst.depth < -0.5f) hasStarSparks = true;
    }
    QVERIFY(hasConfetti);
    QVERIFY(hasStarSparks);

    // Custom preset save / list / load / delete
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    SnowConfig saved;
    saved.flakeDensity = 2400;
    saved.lightsTheme = 3;
    saved.lightsPattern = 1;
    saved.cornerFrostOpacity = 0.65f;
    saved.snowmanEnabled = true;
    saved.iciclesEnabled = true;
    saved.giftMaxCount = 7;
    saved.giftScale = 1.85f;
    saved.giftFallSpeed = 0.75f;
    QVERIFY(SnowConfig::saveCustomPreset(QStringLiteral("Nordic Frost"), saved));

    const QStringList presets = SnowConfig::listCustomPresets();
    QVERIFY(presets.contains(QStringLiteral("Nordic Frost")));

    SnowConfig loaded;
    QVERIFY(SnowConfig::loadCustomPreset(QStringLiteral("Nordic Frost"), loaded));
    QCOMPARE(loaded.flakeDensity, 2400);
    QCOMPARE(loaded.lightsTheme, 3);
    QCOMPARE(loaded.lightsPattern, 1);
    QVERIFY(std::abs(loaded.cornerFrostOpacity - 0.65f) < 1e-4f);
    QVERIFY(loaded.snowmanEnabled);
    QVERIFY(loaded.iciclesEnabled);
    QCOMPARE(loaded.giftMaxCount, 7);
    QVERIFY(std::abs(loaded.giftScale - 1.85f) < 1e-4f);
    QVERIFY(std::abs(loaded.giftFallSpeed - 0.75f) < 1e-4f);

    QVERIFY(SnowConfig::deleteCustomPreset(QStringLiteral("Nordic Frost")));
    QVERIFY(!SnowConfig::listCustomPresets().contains(QStringLiteral("Nordic Frost")));

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnow::testGiftClickToggleAndAirborneClick()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = true;
    cfg.giftMaxCount = 1;
    cfg.giftFallSpeed = 0.4f;
    QVERIFY(cfg.giftClickEnabled);
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 960.0f;
    sleigh.globalY = 180.0f;
    sim.step(1.0f / 60.0f, sleigh);
    QCOMPARE(static_cast<int>(sim.giftDrops().size()), 1);
    QVERIFY(!sim.giftDrops()[0].landed);

    SnowConfig disabled = cfg;
    disabled.giftClickEnabled = false;
    sim.applyConfig(disabled);
    const GiftDrop airborne = sim.giftDrops()[0];
    QRectF hitRect;
    sim.setCursorGlobal(QPointF(airborne.x - 12.0f, airborne.y - 12.0f));
    sim.setCursorGlobal(QPointF(airborne.x, airborne.y - 12.0f));
    QVERIFY(!sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    QVERIFY(!sim.triggerGiftClick(airborne.x, airborne.y - 12.0f, cfg.giftScale));
    QVERIFY(!sim.giftDrops()[0].opening);

    sim.applyConfig(cfg);
    const GiftDrop &clickable = sim.giftDrops()[0];
    QVERIFY(!clickable.landed);
    sim.setCursorGlobal(QPointF(clickable.x - 8.0f, clickable.y - 12.0f));
    sim.setCursorGlobal(QPointF(clickable.x, clickable.y - 12.0f));
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect));
    int hoveredIdx = -1;
    QVERIFY(sim.findHoveredGiftRect(cfg.giftScale, hitRect, &hoveredIdx));
    QCOMPARE(hoveredIdx, 0);
    // Hit rect should stay tight around the visible gift box rather than spanning a wide area.
    const float baseGiftSize = 36.0f * std::clamp(cfg.giftScale, 0.5f, 2.5f);
    const float giftSize = baseGiftSize * std::clamp(clickable.sizeScale, 0.50f, 1.80f);
    QVERIFY(hitRect.width() <= giftSize * 0.85f + 10.0f);
    QVERIFY(hitRect.height() <= giftSize * 0.95f + 10.0f);
    QVERIFY(!sim.triggerGiftClick(clickable.x + 70.0f, clickable.y, cfg.giftScale));
    QVERIFY(sim.triggerGiftClick(clickable.x, clickable.y - 12.0f, cfg.giftScale));
    QVERIFY(sim.giftDrops()[0].opening);

    sleigh.active = false;
    for (int f = 0; f < 20; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.giftDrops().empty());
    QVERIFY(!sim.sparkleInstances().empty());
}

void TestLinuxSnow::testSleighTrailDoesNotWrapAcrossScreen()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.reindeerEnabled = true;
    cfg.sleighGiftDropEnabled = false;
    sim.applyConfig(cfg);

    GlobalSleighState sleigh;
    sleigh.active = true;
    sleigh.globalX = 50.0f;
    sleigh.globalY = 220.0f;
    sleigh.scale = 1.0f;
    sleigh.flipX = false; // left-to-right flight, trail behind on the left

    bool sawSparkles = false;
    for (int f = 0; f < 20; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
        for (const SnowInstanceData &inst : sim.sparkleInstances()) {
            sawSparkles = true;
            QVERIFY2(inst.x < 960.0f, "Sleigh trail must not wrap to the right edge while sleigh is on the left");
        }
    }
    QVERIFY(sawSparkles);
}

void TestLinuxSnow::testUpwardWindowDragScoopsSnow()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("updrag");
    win.rect = QRectF(300.0, 850.0, 1200.0, 200.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    // Advance 5s so layer-2 flakes populate mid-screen (above y=850) without reaching the window yet
    GlobalSleighState sleigh;
    for (int f = 0; f < 300; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    // Drag window rapidly upward through the falling mid-screen flakes (>3px/frame)
    for (int f = 0; f < 26; ++f) {
        win.rect.moveTop(850.0 - static_cast<qreal>(f + 1) * 25.0);
        sim.setWindowsGlobal({win});
        sim.step(1.0f / 60.0f, sleigh);
    }
    float maxH = 0.0f;
    QVERIFY(sim.surfaces().size() >= 2);
    for (float h : sim.surfaces().at(1).heights) {
        maxH = std::max(maxH, h);
    }
    QVERIFY2(maxH > 0.1f, "Dragging a window upward must still scoop/accumulate flakes onto its top edge");
}

void TestLinuxSnow::testWindowSnowDisableAndAutoGustToggle()
{
    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 1800;
    cfg.meltRate = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.windMode = 0;
    cfg.windStrength = 1.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("win-off");
    win.rect = QRectF(200.0, 240.0, 1200.0, 400.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    // With windowSnowEnabled = true, window accumulates snow and auto gusts stay off
    for (int f = 0; f < 450; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.currentGustFactor(), 0.0f);
    QVERIFY(sim.surfaces().at(1).hasSnow);

    // Turning off windowSnowEnabled clears existing window snow while keeping bottom snow
    cfg.windowSnowEnabled = false;
    sim.applyConfig(cfg);
    QVERIFY(!sim.surfaces().at(1).hasSnow);
    for (int f = 0; f < 200; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(!sim.surfaces().at(1).hasSnow);
    QVERIFY(sim.surfaces().at(0).hasSnow);
}

void TestLinuxSnow::testCompactDbusAndWlrootsParsers()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy presetSpy(&bridge, &DBusBridge::presetRequested);
    bridge.updateWindowsCompact(QStringLiteral(
        "tiny\tkitty\t0\t0\t30\t20\t0\n"
        "w2\tkitty\t400\t180\t700\t500\t5\n"
        "w1\tfirefox\t100\t120\t800\t600\t1\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto wins = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(wins.size(), 2);
    QCOMPARE(wins[0].id, QStringLiteral("w1"));
    QCOMPARE(wins[1].id, QStringLiteral("w2"));

    bridge.applyPreset(QStringLiteral("Blizzard"));
    QCOMPARE(presetSpy.count(), 1);
    SnowConfig blizzard;
    QVERIFY(SnowConfig::resolvePreset(presetSpy.takeFirst().at(0).toString(), blizzard));
    QCOMPARE(blizzard.flakeDensity, 2400);

    // Hyprland cursor + clients + layers parsers
    QPointF hCursor;
    QVERIFY(WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("912, 404"), hCursor));
    QCOMPARE(hCursor, QPointF(912.0, 404.0));

    QString activeCls;
    bool activeFs = false;
    QRectF activeRect;
    const auto hWins = WlrootsBridge::parseHyprlandClientsJson(
        QByteArrayLiteral(R"([
            {"address":"0x1","mapped":true,"hidden":false,"at":[120,80],"size":[900,600],"class":"kitty","fullscreen":0,"floating":false,"focusHistoryID":0},
            {"address":"0x2","mapped":true,"hidden":false,"at":[0,0],"size":[1920,1080],"class":"linux-snow","fullscreen":0,"floating":true,"focusHistoryID":1}
        ])"),
        nullptr, &activeCls, &activeFs, &activeRect);
    QCOMPARE(hWins.size(), 1);
    QCOMPARE(hWins[0].resourceClass, QStringLiteral("kitty"));
    QCOMPARE(activeCls, QStringLiteral("kitty"));
    QVERIFY(!activeFs);

    const auto hDocks = WlrootsBridge::parseHyprlandLayersJson(
        QByteArrayLiteral(R"({"eDP-1":{"levels":{"2":[{"namespace":"waybar","x":0,"y":1040,"w":1920,"h":40}]}}})"));
    QCOMPARE(hDocks.size(), 1);
    QCOMPARE(hDocks[0], QRectF(0.0, 1040.0, 1920.0, 40.0));

    // Sway tree parser
    QVector<QRectF> sDocks;
    const auto sWins = WlrootsBridge::parseSwayTreeJson(
        QByteArrayLiteral(R"({
            "type":"workspace","visible":true,
            "nodes":[
                {"type":"dockarea","rect":{"x":0,"y":0,"width":1920,"height":32}},
                {"type":"con","pid":1234,"visible":true,"focused":true,"app_id":"foot","fullscreen_mode":0,"rect":{"x":50,"y":60,"width":800,"height":500}}
            ]
        })"),
        &sDocks);
    QCOMPARE(sDocks.size(), 1);
    QCOMPARE(sWins.size(), 1);
    QCOMPARE(sWins[0].resourceClass, QStringLiteral("foot"));
}

void TestLinuxSnow::testDimmingConfigGustDriftAndHorizontalShedding()
{
    // 1. Active-window dimming config clamp & JSON round-trip
    SnowConfig cfg;
    cfg.activeWindowDimmingEnabled = true;
    cfg.dimmedAppClasses = {QStringLiteral(" Konsole "), QString(), QStringLiteral("konsole"), QStringLiteral("kitty")};
    cfg.dimmedOverlayBrightness = 0.05f;
    cfg.clamp();
    QCOMPARE(cfg.dimmedOverlayBrightness, 0.15f);
    QCOMPARE(cfg.dimmedAppClasses, (QStringList{QStringLiteral("konsole"), QStringLiteral("kitty")}));
    const SnowConfig roundTrip = SnowConfig::fromJsonObject(cfg.toJsonObject());
    QCOMPARE(roundTrip.activeWindowDimmingEnabled, true);
    QCOMPARE(roundTrip.dimmedAppClasses, cfg.dimmedAppClasses);
    QVERIFY(std::abs(roundTrip.dimmedOverlayBrightness - 0.15f) < 1e-4f);

    // 2. D-Bus triggerSleigh + dumpTelemetrySnapshot
    DBusBridge bridge;
    QSignalSpy sleighSpy(&bridge, &DBusBridge::triggerReindeerRequested);
    bridge.triggerSleigh();
    QCOMPARE(sleighSpy.count(), 1);
    bridge.setTelemetryProvider([]() { return QStringLiteral("eDP-1: 144.0 fps"); });
    QCOMPARE(bridge.dumpTelemetrySnapshot(), QStringLiteral("eDP-1: 144.0 fps"));

    // 3. Gust downwind drift & horizontal window-drag edge shedding
    SnowSimulation sim;
    sim.setSeed(77);
    sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
    SnowConfig simCfg;
    simCfg.flakeDensity = 1200;
    simCfg.windStrength = 2.0f;
    simCfg.windMode = 1; // Left -> Right
    simCfg.meltRate = 0.0f;
    simCfg.windowSnowEnabled = true;
    simCfg.windowShakeAvalanche = false; // Isolate horizontal drag shedding
    sim.applyConfig(simCfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("dragWin");
    win.resourceClass = QStringLiteral("dolphin");
    win.rect = QRectF(200.0, 220.0, 480.0, 320.0);
    sim.setWindowsGlobal({win});

    const GlobalSleighState idleSleigh;
    for (int f = 0; f < 200; ++f) {
        sim.step(1.0f / 60.0f, idleSleigh);
    }
    QVERIFY(sim.surfaces().size() >= 2);
    const std::vector<float> &winHeights = sim.surfaces()[1].heights;
    QVERIFY(!winHeights.empty());
    double edgeBefore = 0.0;
    for (size_t i = 0; i < 6 && i < winHeights.size(); ++i) {
        edgeBefore += winHeights[i];
    }
    QVERIFY(edgeBefore > 1.0);

    // Rapid horizontal move right without reversing direction -> sheds trailing left edge
    for (int step = 1; step <= 6; ++step) {
        win.rect = QRectF(200.0 + step * 35.0, 220.0, 480.0, 320.0);
        win.delta = QPointF(35.0, 0.0);
        win.hasPrevious = true;
        sim.setWindowsGlobal({win});
    }
    double edgeAfter = 0.0;
    for (size_t i = 0; i < 6 && i < sim.surfaces()[1].heights.size(); ++i) {
        edgeAfter += sim.surfaces()[1].heights[i];
    }
    QVERIFY(edgeAfter < edgeBefore * 0.85);

    // Strong gust shifts bottom snow center of mass downwind (+X)
    const auto &bottomBefore = sim.surfaces()[0].heights;
    double weightedXBefore = 0.0;
    double totalHBefore = 0.0;
    for (size_t i = 0; i < bottomBefore.size(); ++i) {
        weightedXBefore += static_cast<double>(i) * bottomBefore[i];
        totalHBefore += bottomBefore[i];
    }
    QVERIFY(totalHBefore > 0.0);
    const double comBefore = weightedXBefore / totalHBefore;

    sim.triggerGust();
    for (int f = 0; f < 60; ++f) {
        sim.step(1.0f / 60.0f, idleSleigh);
    }
    const auto &bottomAfter = sim.surfaces()[0].heights;
    double weightedXAfter = 0.0;
    double totalHAfter = 0.0;
    for (size_t i = 0; i < bottomAfter.size(); ++i) {
        weightedXAfter += static_cast<double>(i) * bottomAfter[i];
        totalHAfter += bottomAfter[i];
    }
    QVERIFY(totalHAfter > 0.0);
    const double comAfter = weightedXAfter / totalHAfter;
    QVERIFY(comAfter > comBefore);
}

void TestLinuxSnow::testHybridGpuEnvironmentSelection()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString mesaJsonPath = tempDir.filePath(QStringLiteral("50_mesa.json"));
    {
        QFile f(mesaJsonPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{}");
    }
    const QStringList mesaPaths{mesaJsonPath};

    constexpr const char *kEnvVars[] = {
        "DRI_PRIME",
        "__NV_PRIME_RENDER_OFFLOAD",
        "__EGL_VENDOR_LIBRARY_FILENAMES",
        "__EGL_VENDOR_LIBRARY_DIRS",
        "__GLX_VENDOR_LIBRARY_NAME",
    };
    struct SavedEnv {
        const char *name;
        bool wasSet;
        QByteArray val;
    };
    std::vector<SavedEnv> saved;
    for (const char *v : kEnvVars) {
        saved.push_back({v, qEnvironmentVariableIsSet(v), qgetenv(v)});
        qunsetenv(v);
    }
    auto resetGpuEnv = [&]() {
        for (const char *v : kEnvVars) {
            qunsetenv(v);
        }
    };
    auto makeCard = [&](const QString &drmRoot, const QString &cardName, const QByteArray &vendorHex,
                        const QString &connName, const QByteArray &status) {
        QDir root(drmRoot);
        QVERIFY(root.mkpath(cardName + QStringLiteral("/device")));
        QFile vf(root.filePath(cardName + QStringLiteral("/device/vendor")));
        QVERIFY(vf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        vf.write(vendorHex);
        if (!connName.isEmpty()) {
            QVERIFY(root.mkpath(connName));
            QFile sf(root.filePath(connName + QStringLiteral("/status")));
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            sf.write(status);
        }
    };

    // 1. iGPU only (NVIDIA off): env untouched
    const QString drmIgpuOnly = tempDir.filePath(QStringLiteral("drm_igpu"));
    makeCard(drmIgpuOnly, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "connected\n");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmIgpuOnly, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));
    QVERIFY(!qEnvironmentVariableIsSet("DRI_PRIME"));

    // 2. Hybrid AMD iGPU + NVIDIA: pins GLVND EGL/GLX to Mesa without setting DRI_PRIME
    const QString drmHybrid = tempDir.filePath(QStringLiteral("drm_hybrid"));
    makeCard(drmHybrid, QStringLiteral("card0"), "0x10de\n", QString(), QByteArray());
    makeCard(drmHybrid, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "connected\n");
    QVERIFY(LinuxSnowGpu::configureHybridGpuEnvironment(drmHybrid, mesaPaths));
    QCOMPARE(qEnvironmentVariable("__EGL_VENDOR_LIBRARY_FILENAMES"), mesaJsonPath);
    QCOMPARE(qEnvironmentVariable("__GLX_VENDOR_LIBRARY_NAME"), QStringLiteral("mesa"));
    QVERIFY(!qEnvironmentVariableIsSet("DRI_PRIME"));

    // 3. User override present: skipped even in hybrid topology
    resetGpuEnv();
    qputenv("__NV_PRIME_RENDER_OFFLOAD", "1");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmHybrid, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));

    // 4. dGPU MUX mode (AMD connectors disconnected, NVIDIA present): env untouched
    resetGpuEnv();
    const QString drmMux = tempDir.filePath(QStringLiteral("drm_mux"));
    makeCard(drmMux, QStringLiteral("card0"), "0x10de\n", QString(), QByteArray());
    makeCard(drmMux, QStringLiteral("card1"), "0x1002\n", QStringLiteral("card1-eDP-1"), "disconnected\n");
    QVERIFY(!LinuxSnowGpu::configureHybridGpuEnvironment(drmMux, mesaPaths));
    QVERIFY(!qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"));

    for (const SavedEnv &entry : saved) {
        if (entry.wasSet) {
            qputenv(entry.name, entry.val);
        } else {
            qunsetenv(entry.name);
        }
    }
}

void TestLinuxSnow::testIdleMonitorConfigAndTopExposedSpans()
{
    // 1. Config clamp + JSON round-trip + legacy disabledMonitors migration
    SnowConfig cfg;
    cfg.pauseOnScreenLock = false;
    cfg.idleThrottleEnabled = false;
    cfg.idleTimeoutSec = 5;
    cfg.idleFpsCap = 200;
    cfg.activeWindowLightsEnabled = true;

    MonitorOverride dpOv;
    dpOv.enabled = true;
    dpOv.behindWindowsMode = 7;
    dpOv.decorationsMode = -3;
    cfg.monitorOverrides.insert(QStringLiteral("DP-1"), dpOv);

    MonitorOverride hdmiOv;
    hdmiOv.enabled = false;
    hdmiOv.behindWindowsMode = 2;
    hdmiOv.decorationsMode = 1;
    cfg.monitorOverrides.insert(QStringLiteral("HDMI-A-1"), hdmiOv);
    cfg.clamp();

    QCOMPARE(cfg.idleTimeoutSec, 30);
    QCOMPARE(cfg.idleFpsCap, 60);
    QCOMPARE(cfg.monitorOverrides.value(QStringLiteral("DP-1")).behindWindowsMode, 2);
    QCOMPARE(cfg.monitorOverrides.value(QStringLiteral("DP-1")).decorationsMode, 0);
    QCOMPARE(cfg.disabledMonitors, (QStringList{QStringLiteral("HDMI-A-1")}));

    const SnowConfig rt = SnowConfig::fromJsonObject(cfg.toJsonObject());
    QCOMPARE(rt.pauseOnScreenLock, false);
    QCOMPARE(rt.idleThrottleEnabled, false);
    QCOMPARE(rt.idleTimeoutSec, 30);
    QCOMPARE(rt.idleFpsCap, 60);
    QCOMPARE(rt.activeWindowLightsEnabled, true);
    QCOMPARE(rt.monitorOverrides, cfg.monitorOverrides);
    QCOMPARE(rt.disabledMonitors, cfg.disabledMonitors);

    QJsonObject legacyObj;
    legacyObj["disabledMonitors"] = QJsonArray{QStringLiteral("eDP-1")};
    const SnowConfig migrated = SnowConfig::fromJsonObject(legacyObj);
    QVERIFY(migrated.monitorOverrides.contains(QStringLiteral("eDP-1")));
    QCOMPARE(migrated.monitorOverrides.value(QStringLiteral("eDP-1")).enabled, false);
    QCOMPARE(migrated.disabledMonitors, (QStringList{QStringLiteral("eDP-1")}));

    // 2. topExposedSpans clips cleanly when a higher window occludes part of active window's top edge
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    WindowSurfaceInfo activeWin;
    activeWin.id = QStringLiteral("act");
    activeWin.resourceClass = QStringLiteral("dolphin");
    activeWin.rect = QRectF(100.0, 150.0, 800.0, 500.0); // top edge [100..900] @ y=150
    activeWin.stackingOrder = 1;
    activeWin.isActive = true;

    WindowSurfaceInfo occluder;
    occluder.id = QStringLiteral("occ");
    occluder.resourceClass = QStringLiteral("konsole");
    occluder.rect = QRectF(350.0, 80.0, 250.0, 200.0); // crosses y=150 over [350..600]
    occluder.stackingOrder = 5;
    occluder.isActive = false;

    sim.setWindowsGlobal({activeWin, occluder});
    QCOMPARE(sim.surfaces().size(), size_t(3));
    const AccumSurface &actSurf = sim.surfaces()[1];
    QVERIFY(actSurf.isActive);
    QCOMPARE(actSurf.topExposedSpans.size(), size_t(2));
    QVERIFY(std::abs(actSurf.topExposedSpans[0].x1 - 100.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[0].x2 - 350.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[1].x1 - 600.0f) < 0.5f);
    QVERIFY(std::abs(actSurf.topExposedSpans[1].x2 - 900.0f) < 0.5f);

    // 3. Audio-reactive lights config clamping + Audio Pulse pattern (3)
    SnowConfig audioCfg;
    audioCfg.lightsPattern = 3;
    audioCfg.audioReactiveLightsEnabled = true;
    audioCfg.audioReactiveSensitivity = 9.0f;
    audioCfg.clamp();
    QCOMPARE(audioCfg.lightsPattern, 3);
    QCOMPARE(audioCfg.audioReactiveSensitivity, 2.5f);
    audioCfg.audioReactiveSensitivity = 0.01f;
    audioCfg.clamp();
    QCOMPARE(audioCfg.audioReactiveSensitivity, 0.25f);
    const SnowConfig audioRt = SnowConfig::fromJsonObject(audioCfg.toJsonObject());
    QCOMPARE(audioRt.lightsPattern, 3);
    QCOMPARE(audioRt.audioReactiveLightsEnabled, true);
    QVERIFY(std::abs(audioRt.audioReactiveSensitivity - 0.25f) < 1e-4f);
}

void TestLinuxSnow::testShakeClumpSizeMatchesAccumulatedDepth()
{
    auto measureMeanClumpSize = [](float targetAccumLimit, int simFrames) {
        SnowSimulation sim;
        sim.setSeed(99u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.flakeDensity = 2400;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.accumulationHeightLimit = targetAccumLimit;
        cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = true;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("depth-win");
        win.rect = QRectF(400.0, 220.0, 600.0, 400.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});

        GlobalSleighState idle;
        for (int f = 0; f < simFrames; ++f) {
            sim.step(1.0f / 60.0f, idle);
        }

        for (int i = 0; i < 6; ++i) {
            win.rect.moveLeft((i % 2 == 0) ? 520.0 : 280.0);
            sim.setWindowsGlobal({win});
        }
        sim.step(1.0f / 60.0f, idle);

        double sumSize = 0.0;
        int count = 0;
        for (size_t i = static_cast<size_t>(cfg.flakeDensity); i < sim.instances().size(); ++i) {
            sumSize += sim.instances()[i].size;
            ++count;
        }
        return std::pair<double, int>{(count > 0) ? (sumSize / count) : 0.0, count};
    };

    const auto [thinSize, thinCount] = measureMeanClumpSize(2.0f, 180);
    const auto [deepSize, deepCount] = measureMeanClumpSize(48.0f, 3200);
    QVERIFY(thinCount > 0);
    QVERIFY(deepCount > thinCount);
    QVERIFY2(deepSize > thinSize * 1.8,
             "Deep accumulated snow must drop noticeably larger clumps than thin snow");
}

void TestLinuxSnow::testTitlebarButtonDetectionAndReserves()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString kwinrcPath = tmp.filePath(QStringLiteral("kwinrc"));
    {
        QFile f(kwinrcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[org.kde.kdecoration2]\nButtonsOnLeft=M\nButtonsOnRight=IAX\n");
    }
    const KWinButtonLayout defLayout = loadKWinButtonLayout(kwinrcPath);
    QCOMPARE(defLayout.left, QStringLiteral("M"));
    QCOMPARE(defLayout.right, QStringLiteral("IAX"));

    float lRes = 0.0f, rRes = 0.0f;
    // Borderless / no-buttons window -> spans full width cleanly
    computeTitlebarButtonReserves(defLayout, 0, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 2.0f);

    // SSD window with Close, Min, Max enabled
    computeTitlebarButtonReserves(defLayout, 1 | 2 | 4 | 8, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 76.0f);

    // SSD dialog with Close only
    computeTitlebarButtonReserves(defLayout, 1 | 2, lRes, rRes);
    QCOMPARE(rRes, 28.0f);

    // SSD window with zero close/min/max capabilities -> spans whole width
    computeTitlebarButtonReserves(defLayout, 1, lRes, rRes);
    QCOMPARE(lRes, 2.0f);
    QCOMPARE(rRes, 2.0f);

    // User disabled all right-side buttons in kwinrc -> spans whole width
    {
        QFile f(kwinrcPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[org.kde.kdecoration2]\nButtonsOnLeft=XAI\nButtonsOnRight=\n");
    }
    const KWinButtonLayout leftLayout = loadKWinButtonLayout(kwinrcPath);
    computeTitlebarButtonReserves(leftLayout, 1 | 2 | 4 | 8, lRes, rRes);
    QCOMPARE(lRes, 76.0f);
    QCOMPARE(rRes, 2.0f);

    // Compact D-Bus parser preserves optional titlebarMask
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    bridge.updateWindowsCompact(QStringLiteral(
        "nb\tkitty\t100\t100\t700\t400\t1\t1\t0\n"
        "ssd\tdolphin\t200\t200\t800\t500\t2\t0\t15\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    const auto wins = winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>();
    QCOMPARE(wins.size(), 2);
    QCOMPARE(wins[0].titlebarMask, 0);
    QCOMPARE(wins[1].titlebarMask, 15);
}

void TestLinuxSnow::testDBusPayloadLimits()
{
    DBusBridge bridge;
    QSignalSpy winSpy(&bridge, &DBusBridge::windowsChanged);
    QSignalSpy dockSpy(&bridge, &DBusBridge::docksChanged);
    QSignalSpy cursorSpy(&bridge, &DBusBridge::cursorMoved);

    // Seed a valid window state that rejected payloads must not clobber
    bridge.updateWindowsCompact(QStringLiteral("w1\tkitty\t100\t100\t700\t400\t1\n"));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    winSpy.clear();

    // Oversized window payloads are dropped (JSON + compact), bridge still marked alive
    const QString hugeJson = QStringLiteral("[{\"id\":\"x\"}]") +
                             QString(DBusBridge::kMaxWindowsPayloadChars, QLatin1Char(' '));
    bridge.updateWindowsJson(hugeJson);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);
    QVERIFY(bridge.hasKWinBridgeTraffic());

    bridge.updateWindowsCompact(QString(DBusBridge::kMaxWindowsPayloadChars + 1, QLatin1Char('a')));
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 0);

    // Oversized docks payload is dropped
    bridge.updateDocksJson(QString(DBusBridge::kMaxDocksPayloadChars + 1, QLatin1Char(' ')));
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 0);

    // Compact window list larger than the cap is truncated
    QString compact;
    for (int i = 0; i < DBusBridge::kMaxWindowCount + 50; ++i) {
        if (i > 0) {
            compact += QLatin1Char('\n');
        }
        compact += QStringLiteral("w%1\tkitty\t%2\t100\t700\t400\t%3")
                       .arg(i)
                       .arg(50 + (i % 50) * 10)
                       .arg(i);
    }
    bridge.updateWindowsCompact(compact);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    QCOMPARE(winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>().size(),
             DBusBridge::kMaxWindowCount);

    // JSON window array larger than the cap is truncated
    QString json = QStringLiteral("[");
    for (int i = 0; i < DBusBridge::kMaxWindowCount + 50; ++i) {
        if (i > 0) {
            json += QLatin1Char(',');
        }
        json += QStringLiteral(
                    "{\"id\":\"j%1\",\"cls\":\"kitty\",\"x\":%2,\"y\":100,\"w\":700,\"h\":400,\"stack\":%3}")
                    .arg(i)
                    .arg(50 + (i % 50) * 10)
                    .arg(i);
    }
    json += QLatin1Char(']');
    bridge.updateWindowsJson(json);
    bridge.flushPendingUpdates();
    QCOMPARE(winSpy.count(), 1);
    QCOMPARE(winSpy.takeFirst().at(0).value<QVector<WindowSurfaceInfo>>().size(),
             DBusBridge::kMaxWindowCount);

    // Docks list larger than the cap is truncated
    QString docksJson = QStringLiteral("[");
    for (int i = 0; i < DBusBridge::kMaxDockCount + 10; ++i) {
        if (i > 0) {
            docksJson += QLatin1Char(',');
        }
        docksJson += QStringLiteral("{\"x\":%1,\"y\":1000,\"w\":1920,\"h\":40}").arg(i * 10);
    }
    docksJson += QLatin1Char(']');
    bridge.updateDocksJson(docksJson);
    bridge.flushPendingUpdates();
    QCOMPARE(dockSpy.count(), 1);
    QCOMPARE(dockSpy.takeFirst().at(0).value<QVector<QRectF>>().size(),
             DBusBridge::kMaxDockCount);

    // Cursor: valid, then non-finite / overflow / oversized payloads rejected
    bridge.updateCursorPos(QStringLiteral("100,200"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    cursorSpy.clear();

    bridge.updateCursorPos(QStringLiteral("nan,inf"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);
    bridge.updateCursorPos(QStringLiteral("1e999,-1e999"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);
    bridge.updateCursorPos(QString(DBusBridge::kMaxCursorChars + 1, QLatin1Char('9')));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 0);

    // Valid traffic still accepted after rejections
    bridge.updateCursorPos(QStringLiteral("321,123"));
    bridge.flushPendingUpdates();
    QCOMPARE(cursorSpy.count(), 1);
    QCOMPARE(cursorSpy.takeFirst().at(0).value<QPointF>(), QPointF(321.0, 123.0));
}

void TestLinuxSnow::testSeasonalScheduleWindow()
{
    // Default config is disabled and always active regardless of date.
    const SnowConfig defaults;
    QCOMPARE(defaults.seasonalScheduleEnabled, false);
    QCOMPARE(defaults.scheduleStartMonth, 11);
    QCOMPARE(defaults.scheduleStartDay, 1);
    QCOMPARE(defaults.scheduleEndMonth, 1);
    QCOMPARE(defaults.scheduleEndDay, 31);
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 7, 1)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 10, 31)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(defaults, QDate(2027, 2, 1)));

    // Wrap window (default Nov 1 - Jan 31) is inclusive across the year boundary.
    SnowConfig wrap = defaults;
    wrap.seasonalScheduleEnabled = true;
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2026, 11, 1)));
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(wrap, QDate(2027, 1, 31)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2026, 10, 31)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2027, 2, 1)));
    QVERIFY(!isWithinSeasonWindow(wrap, QDate(2026, 7, 1)));

    // Non-wrap window (Dec 1 - Dec 26) uses inclusive bounds.
    SnowConfig nonWrap = wrap;
    nonWrap.scheduleStartMonth = 12;
    nonWrap.scheduleStartDay = 1;
    nonWrap.scheduleEndMonth = 12;
    nonWrap.scheduleEndDay = 26;
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 1)));
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 16)));
    QVERIFY(isWithinSeasonWindow(nonWrap, QDate(2026, 12, 26)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2026, 11, 30)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2026, 12, 27)));
    QVERIFY(!isWithinSeasonWindow(nonWrap, QDate(2027, 1, 1)));

    // Single-day window matches only that calendar day.
    SnowConfig singleDay = wrap;
    singleDay.scheduleStartMonth = 12;
    singleDay.scheduleStartDay = 25;
    singleDay.scheduleEndMonth = 12;
    singleDay.scheduleEndDay = 25;
    QVERIFY(isWithinSeasonWindow(singleDay, QDate(2026, 12, 25)));
    QVERIFY(!isWithinSeasonWindow(singleDay, QDate(2026, 12, 24)));
    QVERIFY(!isWithinSeasonWindow(singleDay, QDate(2026, 12, 26)));

    // clamp() validates months first and clamps days to the month length (Feb allows 29).
    SnowConfig clamped;
    clamped.seasonalScheduleEnabled = true;
    clamped.scheduleStartMonth = 99;
    clamped.scheduleStartDay = 999;
    clamped.scheduleEndMonth = 2;
    clamped.scheduleEndDay = 31;
    clamped.clamp();
    QCOMPARE(clamped.scheduleStartMonth, 12);
    QCOMPARE(clamped.scheduleStartDay, 31);
    QCOMPARE(clamped.scheduleEndMonth, 2);
    QCOMPARE(clamped.scheduleEndDay, 29);

    clamped.scheduleStartMonth = -4;
    clamped.scheduleStartDay = 0;
    clamped.clamp();
    QCOMPARE(clamped.scheduleStartMonth, 1);
    QCOMPARE(clamped.scheduleStartDay, 1);

    // JSON round-trip writes the current configVersion and all five keys.
    const QJsonObject obj = clamped.toJsonObject();
    QCOMPARE(obj.value(QStringLiteral("configVersion")).toInt(), SnowConfig::kConfigVersion);
    QVERIFY(obj.contains(QStringLiteral("seasonalScheduleEnabled")));
    QVERIFY(obj.contains(QStringLiteral("scheduleStartMonth")));
    QVERIFY(obj.contains(QStringLiteral("scheduleStartDay")));
    QVERIFY(obj.contains(QStringLiteral("scheduleEndMonth")));
    QVERIFY(obj.contains(QStringLiteral("scheduleEndDay")));
    QCOMPARE(obj.value(QStringLiteral("seasonalScheduleEnabled")).toBool(), true);
    QCOMPARE(obj.value(QStringLiteral("scheduleStartMonth")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("scheduleStartDay")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("scheduleEndMonth")).toInt(), 2);
    QCOMPARE(obj.value(QStringLiteral("scheduleEndDay")).toInt(), 29);

    const SnowConfig roundTrip = SnowConfig::fromJsonObject(obj);
    QCOMPARE(roundTrip.seasonalScheduleEnabled, true);
    QCOMPARE(roundTrip.scheduleStartMonth, 1);
    QCOMPARE(roundTrip.scheduleStartDay, 1);
    QCOMPARE(roundTrip.scheduleEndMonth, 2);
    QCOMPARE(roundTrip.scheduleEndDay, 29);

    // Legacy v10 JSON without the new keys loads with schedule disabled and default dates.
    const QJsonObject v10 = QJsonDocument::fromJson(QByteArrayLiteral(
        R"({"configVersion":10,"flakeDensity":900,"meltRate":0.5})")).object();
    QVERIFY(!v10.isEmpty());
    const SnowConfig migrated = SnowConfig::fromJsonObject(v10);
    QCOMPARE(migrated.flakeDensity, 900);
    QCOMPARE(migrated.seasonalScheduleEnabled, false);
    QCOMPARE(migrated.scheduleStartMonth, 11);
    QCOMPARE(migrated.scheduleStartDay, 1);
    QCOMPARE(migrated.scheduleEndMonth, 1);
    QCOMPARE(migrated.scheduleEndDay, 31);
    QVERIFY(isWithinSeasonWindow(migrated, QDate(2026, 7, 1)));
}

void TestLinuxSnow::testSimulationFrameRateIndependence()
{
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    cfg.reindeerEnabled = false;

    SnowSimulation sim20;
    SnowSimulation sim120;
    const QRectF screen(0.0, 0.0, 1920.0, 1080.0);
    sim20.resize(screen);
    sim120.resize(screen);
    sim20.setSeed(12345u);
    sim120.setSeed(12345u);
    sim20.applyConfig(cfg);
    sim120.applyConfig(cfg);

    auto advanceFrame = [](SnowSimulation &sim, float frameDt, const GlobalSleighState &sleigh) {
        const int substeps = std::clamp(static_cast<int>(std::ceil(frameDt / 0.017f)), 1, 6);
        const float substepDt = frameDt / static_cast<float>(substeps);
        for (int s = 0; s < substeps; ++s) {
            sim.step(substepDt, sleigh);
        }
    };

    GlobalSleighState sleigh;
    constexpr float kWallSec = 12.0f;
    constexpr float kFrameDt20 = 0.05f;
    const float kFrameDt120 = 1.0f / 120.0f;
    const int frames20 = static_cast<int>(kWallSec / kFrameDt20 + 0.5f);
    const int frames120 = static_cast<int>(kWallSec / kFrameDt120 + 0.5f);
    for (int f = 0; f < frames20; ++f) {
        advanceFrame(sim20, kFrameDt20, sleigh);
    }
    for (int f = 0; f < frames120; ++f) {
        advanceFrame(sim120, kFrameDt120, sleigh);
    }
    QVERIFY(std::abs(sim20.elapsedTime() - kWallSec) < 1e-3f);
    QVERIFY(std::abs(sim120.elapsedTime() - kWallSec) < 1e-3f);

    auto meanFlakeY = [](const SnowSimulation &sim) {
        const auto pool = sim.exportGpuParticlePool();
        const size_t activeCount = static_cast<size_t>(std::clamp(
            sim.activeParticleCount(), 0, static_cast<int>(pool.size())));
        double sum = 0.0;
        for (size_t i = 0; i < activeCount; ++i) {
            sum += pool[i].y;
        }
        return static_cast<float>(sum / std::max<size_t>(1, activeCount));
    };
    auto totalPileHeight = [](const SnowSimulation &sim) {
        double sum = 0.0;
        for (const AccumSurface &surf : sim.surfaces()) {
            for (float h : surf.heights) {
                sum += h;
            }
        }
        return static_cast<float>(sum);
    };

    const float meanY20 = meanFlakeY(sim20);
    const float meanY120 = meanFlakeY(sim120);
    const float pile20 = totalPileHeight(sim20);
    const float pile120 = totalPileHeight(sim120);
    QVERIFY2(pile20 > 1.0f && pile120 > 1.0f, "Expected visible accumulation in both runs");
    const float meanRelDiff = std::abs(meanY20 - meanY120) /
                              std::max(1e-3f, 0.5f * (meanY20 + meanY120));
    const float pileRelDiff = std::abs(pile20 - pile120) /
                              std::max(1e-3f, 0.5f * (pile20 + pile120));
    QVERIFY2(meanRelDiff <= 0.03f,
             qPrintable(QStringLiteral("mean flake Y differs %1%% (20fps=%2, 120fps=%3)")
                            .arg(meanRelDiff * 100.0f, 0, 'f', 2)
                            .arg(meanY20, 0, 'f', 2)
                            .arg(meanY120, 0, 'f', 2)));
    QVERIFY2(pileRelDiff <= 0.03f,
             qPrintable(QStringLiteral("pile height differs %1%% (20fps=%2, 120fps=%3)")
                            .arg(pileRelDiff * 100.0f, 0, 'f', 2)
                            .arg(pile20, 0, 'f', 2)
                            .arg(pile120, 0, 'f', 2)));
}

void TestLinuxSnow::testFpsCapRamp()
{
    FpsCapRamp ramp;
    QCOMPARE(ramp.effectiveCapFps(), 0);
    QCOMPARE(ramp.update(0.0, 0, 120.0), 0);
    QVERIFY(!ramp.isRamping());

    constexpr double dt = 1.0 / 60.0;
    double prevHz = ramp.currentCapHz();
    for (int i = 0; i < 60; ++i) {
        const int cap = ramp.update(dt, 20, 120.0);
        QVERIFY(ramp.currentCapHz() <= prevHz + 1e-6);
        QVERIFY(cap >= 20);
        prevHz = ramp.currentCapHz();
    }
    QVERIFY2(std::abs(ramp.currentCapHz() - 70.0) < 2.0,
             qPrintable(QStringLiteral("mid-ramp cap=%1 expected ~70").arg(ramp.currentCapHz())));
    QVERIFY(ramp.isRamping());

    for (int i = 0; i < 65; ++i) {
        const int cap = ramp.update(dt, 20, 120.0);
        QVERIFY(ramp.currentCapHz() <= prevHz + 1e-6);
        QVERIFY(cap >= 20);
        prevHz = ramp.currentCapHz();
    }
    QVERIFY(std::abs(ramp.currentCapHz() - 20.0) < 1e-6);
    QVERIFY(!ramp.isRamping());
    QCOMPARE(ramp.effectiveCapFps(), 20);

    // Wake-up snaps back to native immediately (even with dt = 0).
    QCOMPARE(ramp.update(0.0, 0, 120.0), 0);
    QVERIFY(ramp.currentCapHz() >= 120.0 - 1e-6);
    QVERIFY(!ramp.isRamping());

    // At or above native refresh reports 0 (uncapped); tightening starts a ramp.
    FpsCapRamp nativeRamp;
    QCOMPARE(nativeRamp.update(0.0, 120, 120.0), 0);
    QCOMPARE(nativeRamp.update(0.0, 144, 120.0), 0);
    QCOMPARE(nativeRamp.update(0.0, 30, 120.0), 0); // ramp begins at native
    QVERIFY(nativeRamp.isRamping());
    QCOMPARE(nativeRamp.update(0.5, 30, 120.0), 98);
    QCOMPARE(nativeRamp.update(0.0, 0, 120.0), 0);
    FpsCapRamp steadyRamp;
    QCOMPARE(steadyRamp.update(0.0, 30, 120.0), 30);

    // Rapid target flips: every active frame is uncapped and idle frames stay near
    // native without oscillating around a middle value or drifting downward.
    FpsCapRamp flipRamp;
    QCOMPARE(flipRamp.update(0.0, 0, 120.0), 0);
    int minIdleCap = 120;
    for (int i = 0; i < 240; ++i) {
        if ((i & 1) == 0) {
            const int cap = flipRamp.update(dt, 20, 120.0);
            QVERIFY(cap >= 20);
            QVERIFY(cap <= 120);
            minIdleCap = std::min(minIdleCap, cap);
        } else {
            QCOMPARE(flipRamp.update(dt, 0, 120.0), 0);
            QVERIFY(flipRamp.currentCapHz() >= 120.0 - 1e-6);
        }
    }
    QVERIFY2(minIdleCap >= 115,
             qPrintable(QStringLiteral("rapid flips dipped idle cap to %1").arg(minIdleCap)));

    flipRamp.reset();
    QCOMPARE(flipRamp.effectiveCapFps(), 0);
}

void TestLinuxSnow::testComputePathSubstepParity()
{
    QSurfaceFormat fmt;
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    QOpenGLContext ctx;
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    const QSurfaceFormat actualFmt = ctx.format();
    if (actualFmt.majorVersion() < 4 ||
        (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    QOffscreenSurface surface;
    surface.setFormat(actualFmt);
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();

    auto pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
    auto pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
    auto pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
    auto pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
    auto pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
    auto pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
    auto pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
    auto pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
    auto pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
    auto pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
    auto pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
    auto pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
    auto pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
    auto pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
    auto pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
    auto pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
    auto pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
    auto pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
    auto pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
    auto pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
    auto pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
    auto pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
    auto pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
    auto pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
    auto pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
    auto pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
    auto pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
    auto pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");

    if (!pCreateShader || !pShaderSource || !pCompileShader || !pGetShaderiv ||
        !pGetShaderInfoLog || !pDeleteShader || !pCreateProgram || !pAttachShader ||
        !pLinkProgram || !pGetProgramiv || !pGetProgramInfoLog || !pDeleteProgram ||
        !pUseProgram || !pGetUniformLocation || !pUniform1i || !pUniform1ui ||
        !pUniform1f || !pUniform2f || !pGenBuffers || !pBindBuffer || !pBufferData ||
        !pBindBufferBase || !pGetBufferSubData || !pDeleteBuffers || !pDispatchCompute ||
        !pMemoryBarrier || !pFinish || !pGetError) {
        ctx.doneCurrent();
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlCompileStatus = 0x8B81;
    constexpr GLenum kGlLinkStatus = 0x8B82;
    constexpr GLenum kGlShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kGlShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kGlDynamicCopy = 0x88EA;
    constexpr GLenum kGlDynamicDraw = 0x88E8;

    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    const QString shaderPath = QDir(thisFile.absolutePath())
                                   .absoluteFilePath(QStringLiteral("../resources/shaders/snow_sim.comp"));
    QFile shaderFile(shaderPath);
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("Failed to open %1").arg(shaderPath)));
    const QByteArray source = shaderFile.readAll();
    const char *sourcePtr = source.constData();
    const GLuint shader = pCreateShader(kGlComputeShader);
    pShaderSource(shader, 1, &sourcePtr, nullptr);
    pCompileShader(shader);
    GLint compileStatus = 0;
    pGetShaderiv(shader, kGlCompileStatus, &compileStatus);
    if (compileStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetShaderInfoLog(shader, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_sim.comp compile failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }
    const GLuint program = pCreateProgram();
    pAttachShader(program, shader);
    pLinkProgram(program);
    pDeleteShader(shader);
    GLint linkStatus = 0;
    pGetProgramiv(program, kGlLinkStatus, &linkStatus);
    if (linkStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetProgramInfoLog(program, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_sim.comp link failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }

    constexpr int kMaxBins = 32;
    constexpr int kParticleCount = 128;
    std::vector<GpuParticleRaw> baseParticles(kParticleCount);
    for (int i = 0; i < kParticleCount; ++i) {
        const int bin = i % kMaxBins;
        GpuParticleRaw p{};
        p.posVel[0] = bin * 2.0f + 1.0f;
        p.posVel[1] = 94.0f; // falls across the surface during the second substep
        p.posVel[2] = 0.0f;
        p.posVel[3] = 200.0f;
        p.phys[0] = 200.0f;
        p.phys[1] = 6.0f;
        p.style[0] = 1.0f;
        p.style[1] = 0.5f;
        p.style[3] = 1.0f;
        p.extra[1] = 0.55f;
        p.extra[2] = 1.0f; // layer 1 (lands on bottom surface)
        baseParticles[i] = p;
    }
    GpuSurfaceRaw surfaceData{};
    surfaceData.rect[0] = 0.0f;
    surfaceData.rect[1] = 100.0f;
    surfaceData.rect[2] = 64.0f;
    surfaceData.rect[3] = 100.0f;
    surfaceData.meta[0] = kMaxBins;
    surfaceData.meta[1] = 1;

    GLuint buffers[6] = {};
    pGenBuffers(6, buffers);
    const std::vector<float> visibility(kMaxBins, 1.0f);
    std::vector<float> heights(kMaxBins * 2, 0.0f);
    std::vector<SnowInstanceRaw> instances(kParticleCount);

    auto runVariant = [&](int substeps, float frameDt, quint64 &outDepositSum) -> bool {
        std::vector<GpuParticleRaw> particles = baseParticles;
        std::vector<GLuint> deposits(kMaxBins, 0u);
        std::fill(heights.begin(), heights.end(), 0.0f);
        pBindBuffer(kGlShaderStorageBuffer, buffers[0]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(particles.size() * sizeof(GpuParticleRaw)),
                    particles.data(), kGlDynamicCopy);
        pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(instances.size() * sizeof(SnowInstanceRaw)),
                    instances.data(), kGlDynamicCopy);
        pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
        pBufferData(kGlShaderStorageBuffer, static_cast<GLsizeiptr>(sizeof(surfaceData)),
                    &surfaceData, kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                    deposits.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[4]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                    heights.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[5]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                    visibility.data(), kGlDynamicDraw);
        for (GLuint i = 0; i < 6; ++i) {
            pBindBufferBase(kGlShaderStorageBuffer, i, buffers[i]);
        }
        pUseProgram(program);
        auto u = [&](const char *name) { return pGetUniformLocation(program, name); };
        const float substepDt = frameDt / static_cast<float>(substeps);
        pUniform1ui(u("uParticleCount"), kParticleCount);
        pUniform1f(u("uDt"), substepDt);
        pUniform1f(u("uTime"), 0.0f);
        pUniform2f(u("uScreenSize"), 200.0f, 200.0f);
        pUniform1i(u("uSurfaceCount"), 1);
        pUniform1i(u("uMaxBins"), kMaxBins);
        pUniform1f(u("uBinWidth"), 2.0f);
        pUniform1f(u("uFallSpeed"), 1.0f);
        pUniform1f(u("uFlakeScale"), 1.0f);
        pUniform1f(u("uWindStrength"), 0.0f);
        pUniform1f(u("uTimeWindBase"), 0.0f);
        pUniform1f(u("uParallaxFactor"), 1.0f);
        pUniform1f(u("uRelaxFactor"),
                   std::clamp(1.0f - std::exp(-3.4f * substepDt), 0.0f, 0.24f));
        pUniform1f(u("uAccumLimit"), 24.0f);
        pUniform1i(u("uWindowSnowEnabled"), 1);
        pUniform1i(u("uCursorActive"), 0);
        pUniform2f(u("uCursorPos"), 0.0f, 0.0f);
        pUniform2f(u("uCursorVel"), 0.0f, 0.0f);
        pUniform1f(u("uRepulsionRadius"), 84.0f);
        pUniform1f(u("uRepulsionForce"), 0.0f);

        const GLuint groups = static_cast<GLuint>((kParticleCount + 127) / 128);
        for (int sub = 0; sub < substeps; ++sub) {
            pUniform1ui(u("uFrameSeed"), 1234u + static_cast<GLuint>(sub));
            pDispatchCompute(groups, 1, 1);
            if (sub + 1 < substeps) {
                pMemoryBarrier(kGlShaderStorageBarrierBit);
            }
        }
        pFinish();
        pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
        pGetBufferSubData(kGlShaderStorageBuffer, 0,
                          static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                          deposits.data());
        pBindBuffer(kGlShaderStorageBuffer, 0);
        quint64 sum = 0;
        for (GLuint amount : deposits) {
            sum += amount;
        }
        outDepositSum = sum;
        return pGetError() == 0;
    };

    quint64 oneStepSum = 0;
    quint64 threeSubstepSum = 0;
    const bool okOne = runVariant(1, 0.05f, oneStepSum);
    const bool okThree = runVariant(3, 0.05f, threeSubstepSum);
    pDeleteBuffers(6, buffers);
    pDeleteProgram(program);
    ctx.doneCurrent();

    QVERIFY2(okOne && okThree, "Compute dispatch produced a GL error");
    QVERIFY2(oneStepSum > 0, "Compute sim deposited no snow");
    QCOMPARE(threeSubstepSum, oneStepSum);
}

void TestLinuxSnow::testWindowPileParity()
{
    auto medianExposedHeight = [](const AccumSurface &surface) {
        std::vector<float> heights;
        heights.reserve(surface.heights.size());
        const size_t count = std::min(surface.heights.size(), surface.visibility.size());
        for (size_t i = 0; i < count; ++i) {
            if (surface.visibility[i] > 0.5f) {
                heights.push_back(surface.heights[i]);
            }
        }
        if (heights.empty()) {
            return 0.0f;
        }
        const size_t mid = heights.size() / 2;
        std::nth_element(heights.begin(),
                         heights.begin() + static_cast<std::vector<float>::difference_type>(mid),
                         heights.end());
        const float upper = heights[mid];
        if ((heights.size() & 1u) != 0u) {
            return upper;
        }
        const float lower = *std::max_element(
            heights.begin(), heights.begin() + static_cast<std::vector<float>::difference_type>(mid));
        return 0.5f * (lower + upper);
    };

    struct PileResult {
        float bottomMedian = 0.0f;
        float windowMedian = 0.0f;
        double windowTotal = 0.0;
    };
    auto runParity = [&](float boost) {
        SnowSimulation sim;
        sim.setSeed(12345u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        // Equilibrium parity is measured without periodic auto-gust transients.
        cfg.autoGustsEnabled = false;
        cfg.windowSnowBoost = boost;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("pile-parity-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0); // half the screen width
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});

        GlobalSleighState sleigh;
        constexpr float kDt = 1.0f / 60.0f;
        constexpr int kSteps = 120 * 60;
        for (int f = 0; f < kSteps; ++f) {
            sim.step(kDt, sleigh);
        }
        PileResult result;
        if (sim.surfaces().size() >= 2) {
            result.bottomMedian = medianExposedHeight(sim.surfaces()[0]);
            result.windowMedian = medianExposedHeight(sim.surfaces()[1]);
            for (float h : sim.surfaces()[1].heights) {
                result.windowTotal += static_cast<double>(h);
            }
        }
        return result;
    };

    const PileResult parity1 = runParity(1.0f);
    QVERIFY2(parity1.bottomMedian > 0.5f, "Bottom pile should be visible at 120 s");
    QVERIFY2(parity1.windowMedian > 0.5f, "Window pile should be visible at 120 s");
    const float parityRatio = parity1.windowMedian / parity1.bottomMedian;
    QVERIFY2(std::abs(parityRatio - 1.0f) <= 0.15f,
             qPrintable(QStringLiteral("Window/bottom parity ratio %1 (bottom=%2, window=%3)")
                            .arg(parityRatio, 0, 'f', 3)
                            .arg(parity1.bottomMedian, 0, 'f', 3)
                            .arg(parity1.windowMedian, 0, 'f', 3)));

    // Deposit rate must scale linearly with windowSnowBoost. Disable melt and wind drift so the
    // total stored window height after 30 s is exactly the integrated deposit gain.
    auto measureWindowDeposit = [&](float boost) {
        SnowSimulation sim;
        sim.setSeed(2468u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.windowSnowBoost = boost;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("deposit-rate-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();

        GlobalSleighState sleigh;
        constexpr float kDt = 1.0f / 60.0f;
        for (int f = 0; f < 30 * 60; ++f) {
            sim.step(kDt, sleigh);
        }
        double total = 0.0;
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[1].heights) {
                total += static_cast<double>(h);
            }
        }
        return total;
    };

    const double deposit1 = measureWindowDeposit(1.0f);
    const double deposit2 = measureWindowDeposit(2.0f);
    QVERIFY2(deposit1 > 1.0, "Expected window deposit in baseline run");
    const double depositRatio = deposit2 / deposit1;
    QVERIFY2(std::abs(depositRatio - 2.0) <= 0.15,
             qPrintable(QStringLiteral("windowSnowBoost=2.0 deposit ratio %1 (1.0=%2, 2.0=%3)")
                            .arg(depositRatio, 0, 'f', 3)
                            .arg(deposit1, 0, 'f', 3)
                            .arg(deposit2, 0, 'f', 3)));
}

void TestLinuxSnow::testComputeWindowDepositParity()
{
    QSurfaceFormat fmt;
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    QOpenGLContext ctx;
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    const QSurfaceFormat actualFmt = ctx.format();
    if (actualFmt.majorVersion() < 4 ||
        (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    QOffscreenSurface surface;
    surface.setFormat(actualFmt);
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();

    auto pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
    auto pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
    auto pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
    auto pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
    auto pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
    auto pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
    auto pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
    auto pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
    auto pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
    auto pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
    auto pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
    auto pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
    auto pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
    auto pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
    auto pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
    auto pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
    auto pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
    auto pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
    auto pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
    auto pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
    auto pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
    auto pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
    auto pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
    auto pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
    auto pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
    auto pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
    auto pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
    auto pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");

    if (!pCreateShader || !pShaderSource || !pCompileShader || !pGetShaderiv ||
        !pGetShaderInfoLog || !pDeleteShader || !pCreateProgram || !pAttachShader ||
        !pLinkProgram || !pGetProgramiv || !pGetProgramInfoLog || !pDeleteProgram ||
        !pUseProgram || !pGetUniformLocation || !pUniform1i || !pUniform1ui ||
        !pUniform1f || !pUniform2f || !pGenBuffers || !pBindBuffer || !pBufferData ||
        !pBindBufferBase || !pGetBufferSubData || !pDeleteBuffers || !pDispatchCompute ||
        !pMemoryBarrier || !pFinish || !pGetError) {
        ctx.doneCurrent();
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlCompileStatus = 0x8B81;
    constexpr GLenum kGlLinkStatus = 0x8B82;
    constexpr GLenum kGlShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kGlShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kGlDynamicCopy = 0x88EA;
    constexpr GLenum kGlDynamicDraw = 0x88E8;

    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    const QString simShaderPath = QDir(thisFile.absolutePath())
                                      .absoluteFilePath(QStringLiteral("../resources/shaders/snow_sim.comp"));
    const QString accumShaderPath = QDir(thisFile.absolutePath())
                                        .absoluteFilePath(QStringLiteral("../resources/shaders/snow_accum.comp"));

    QByteArray lastShaderError;
    auto compileProgram = [&](const QString &shaderPath) -> GLuint {
        QFile shaderFile(shaderPath);
        if (!shaderFile.open(QIODevice::ReadOnly)) {
            lastShaderError = QStringLiteral("Failed to open %1").arg(shaderPath).toUtf8();
            return 0;
        }
        const QByteArray source = shaderFile.readAll();
        const char *sourcePtr = source.constData();
        const GLuint shader = pCreateShader(kGlComputeShader);
        pShaderSource(shader, 1, &sourcePtr, nullptr);
        pCompileShader(shader);
        GLint compileStatus = 0;
        pGetShaderiv(shader, kGlCompileStatus, &compileStatus);
        if (compileStatus == 0) {
            char log[4096] = {};
            GLsizei len = 0;
            pGetShaderInfoLog(shader, sizeof(log), &len, log);
            lastShaderError = QStringLiteral("%1 compile failed: %2")
                                  .arg(shaderPath, QString::fromLatin1(log, static_cast<int>(len)))
                                  .toUtf8();
            pDeleteShader(shader);
            return 0;
        }
        const GLuint program = pCreateProgram();
        pAttachShader(program, shader);
        pLinkProgram(program);
        pDeleteShader(shader);
        GLint linkStatus = 0;
        pGetProgramiv(program, kGlLinkStatus, &linkStatus);
        if (linkStatus == 0) {
            char log[4096] = {};
            GLsizei len = 0;
            pGetProgramInfoLog(program, sizeof(log), &len, log);
            lastShaderError = QStringLiteral("%1 link failed: %2")
                                  .arg(shaderPath, QString::fromLatin1(log, static_cast<int>(len)))
                                  .toUtf8();
            pDeleteProgram(program);
            return 0;
        }
        return program;
    };

    const GLuint simProgram = compileProgram(simShaderPath);
    QVERIFY2(simProgram != 0, lastShaderError.constData());
    const GLuint accumProgram = compileProgram(accumShaderPath);
    QVERIFY2(accumProgram != 0, lastShaderError.constData());
    pDeleteProgram(accumProgram);

    SnowConfig cfg;
    cfg.flakeDensity = 2000;
    cfg.fallSpeed = 2.0f;
    cfg.windStrength = 0.0f;
    cfg.meltRate = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowBoost = 1.0f;

    WindowSurfaceInfo win;
    win.id = QStringLiteral("gpu-parity-window");
    win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
    win.stackingOrder = 1;

    auto setupSim = [&](SnowSimulation &sim, float boost) {
        sim.setSeed(4242u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig c = cfg;
        c.windowSnowBoost = boost;
        sim.applyConfig(c);
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
    };

    SnowSimulation sim1;
    setupSim(sim1, 1.0f);
    const auto initialParticlePool = sim1.exportGpuParticlePool();
    const size_t initialActiveCount = static_cast<size_t>(std::clamp(
        sim1.activeParticleCount(), 0, static_cast<int>(initialParticlePool.size())));
    const int maxBins = sim1.maxBins();
    struct SurfSnap {
        float localX = 0.0f;
        float localY = 0.0f;
        float width = 0.0f;
        float prevLocalY = 0.0f;
        int bins = 0;
    };
    std::vector<SurfSnap> surfSnaps;
    for (const AccumSurface &s : sim1.surfaces()) {
        surfSnaps.push_back(SurfSnap{s.localX, s.localY, s.width, s.prevLocalY,
                                     static_cast<int>(s.heights.size())});
    }
    QVERIFY2(surfSnaps.size() >= 2, "Expected bottom and window surfaces");

    constexpr float kDt = 1.0f / 60.0f;
    constexpr int kSteps = 24;
    GlobalSleighState sleigh;
    std::vector<float> stepTimes;
    stepTimes.reserve(kSteps);
    for (int stepIdx = 0; stepIdx < kSteps; ++stepIdx) {
        sim1.step(kDt, sleigh);
        stepTimes.push_back(sim1.elapsedTime());
    }

    auto surfaceSums = [](const SnowSimulation &sim) {
        std::pair<double, double> sums{0.0, 0.0};
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[0].heights) {
                sums.first += static_cast<double>(h);
            }
            for (float h : sim.surfaces()[1].heights) {
                sums.second += static_cast<double>(h);
            }
        }
        return sums;
    };
    const std::pair<double, double> cpu1 = surfaceSums(sim1);

    SnowSimulation sim2;
    setupSim(sim2, 2.0f);
    for (int stepIdx = 0; stepIdx < kSteps; ++stepIdx) {
        sim2.step(kDt, sleigh);
    }
    const std::pair<double, double> cpu2 = surfaceSums(sim2);

    auto runGpu = [&](bool useShaderDefaults, float boost, double &outBottom, double &outWindow) -> bool {
        const int surfCount = static_cast<int>(surfSnaps.size());
        std::vector<GpuParticleRaw> particles(initialActiveCount);
        for (size_t i = 0; i < initialActiveCount; ++i) {
            const GpuParticleData &p = initialParticlePool[i];
            GpuParticleRaw r{};
            r.posVel[0] = p.x;
            r.posVel[1] = p.y;
            r.posVel[2] = p.vx;
            r.posVel[3] = p.vy;
            r.phys[0] = p.baseSpeed;
            r.phys[1] = p.size;
            r.phys[2] = p.rotation;
            r.phys[3] = p.rotSpeed;
            r.style[0] = p.alpha;
            r.style[1] = p.softness;
            r.style[2] = p.phase;
            r.style[3] = p.flutterFreq;
            r.extra[0] = p.flutterAmp;
            r.extra[1] = p.depth;
            r.extra[2] = p.layer;
            r.extra[3] = p.spriteIndex;
            particles[i] = r;
        }
        std::vector<SnowInstanceRaw> instances(particles.size());
        std::vector<GpuSurfaceRaw> gsurfs(static_cast<size_t>(surfCount));
        for (int row = 0; row < surfCount; ++row) {
            const SurfSnap &s = surfSnaps[static_cast<size_t>(row)];
            gsurfs[static_cast<size_t>(row)].rect[0] = s.localX;
            gsurfs[static_cast<size_t>(row)].rect[1] = s.localY;
            gsurfs[static_cast<size_t>(row)].rect[2] = s.width;
            gsurfs[static_cast<size_t>(row)].rect[3] = s.prevLocalY;
            gsurfs[static_cast<size_t>(row)].meta[0] = s.bins;
            gsurfs[static_cast<size_t>(row)].meta[1] = 1;
            gsurfs[static_cast<size_t>(row)].meta[2] = 0;
            gsurfs[static_cast<size_t>(row)].meta[3] = 0;
        }
        const size_t totalCells = static_cast<size_t>(surfCount) * static_cast<size_t>(maxBins);
        std::vector<GLuint> deposits(totalCells, 0u);
        std::vector<float> heights(totalCells * 2, 0.0f);
        std::vector<float> visibility(totalCells, 0.0f);
        for (int row = 0; row < surfCount; ++row) {
            const int bins = std::min(maxBins, surfSnaps[static_cast<size_t>(row)].bins);
            for (int b = 0; b < bins; ++b) {
                visibility[static_cast<size_t>(row) * static_cast<size_t>(maxBins) +
                           static_cast<size_t>(b)] = 1.0f;
            }
        }

        GLuint buffers[6] = {};
        pGenBuffers(6, buffers);
        pBindBuffer(kGlShaderStorageBuffer, buffers[0]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(particles.size() * sizeof(GpuParticleRaw)),
                    particles.data(), kGlDynamicCopy);
        pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(instances.size() * sizeof(SnowInstanceRaw)),
                    instances.data(), kGlDynamicCopy);
        pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(gsurfs.size() * sizeof(GpuSurfaceRaw)),
                    gsurfs.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                    deposits.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[4]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                    heights.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[5]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                    visibility.data(), kGlDynamicDraw);
        for (GLuint i = 0; i < 6; ++i) {
            pBindBufferBase(kGlShaderStorageBuffer, i, buffers[i]);
        }

        pUseProgram(simProgram);
        auto u = [&](const char *name) { return pGetUniformLocation(simProgram, name); };
        pUniform1ui(u("uParticleCount"), static_cast<GLuint>(particles.size()));
        pUniform1f(u("uDt"), kDt);
        pUniform2f(u("uScreenSize"), 1920.0f, 1080.0f);
        pUniform1i(u("uSurfaceCount"), surfCount);
        pUniform1i(u("uMaxBins"), maxBins);
        pUniform1f(u("uBinWidth"), 2.0f);
        pUniform1f(u("uFallSpeed"), cfg.fallSpeed);
        pUniform1f(u("uFlakeScale"), cfg.flakeScale);
        pUniform1f(u("uWindStrength"), 0.0f);
        pUniform1f(u("uTimeWindBase"), 0.0f);
        pUniform1f(u("uParallaxFactor"), cfg.parallaxDepth);
        pUniform1f(u("uRelaxFactor"), std::clamp(1.0f - std::exp(-3.4f * kDt), 0.0f, 0.24f));
        pUniform1f(u("uAccumLimit"), cfg.accumulationHeightLimit);
        pUniform1i(u("uWindowSnowEnabled"), 1);
        pUniform1i(u("uCursorActive"), 0);
        pUniform2f(u("uCursorPos"), 0.0f, 0.0f);
        pUniform2f(u("uCursorVel"), 0.0f, 0.0f);
        pUniform1f(u("uRepulsionRadius"), cfg.mouseRepulsionRadius);
        pUniform1f(u("uRepulsionForce"), 0.0f);
        if (!useShaderDefaults) {
            pUniform1ui(u("uWindowDepositLayerMask"),
                        static_cast<GLuint>(SnowSimulation::kWindowDepositLayerMask));
            pUniform1f(u("uWindowDepositBoost"), SnowSimulation::kBaseWindowDepositBoost * boost);
        }

        const GLuint groups = static_cast<GLuint>((particles.size() + 127) / 128);
        for (int stepIdx = 0; stepIdx < kSteps; ++stepIdx) {
            pUniform1f(u("uTime"), stepTimes[static_cast<size_t>(stepIdx)]);
            pUniform1ui(u("uFrameSeed"), static_cast<GLuint>(1 + stepIdx));
            pDispatchCompute(groups, 1, 1);
            if (stepIdx + 1 < kSteps) {
                pMemoryBarrier(kGlShaderStorageBarrierBit);
            }
        }
        pFinish();
        pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
        pGetBufferSubData(kGlShaderStorageBuffer, 0,
                          static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                          deposits.data());
        pBindBuffer(kGlShaderStorageBuffer, 0);
        const GLenum err = pGetError();
        pDeleteBuffers(6, buffers);

        double bottomSum = 0.0;
        double windowSum = 0.0;
        const int bottomBins = std::min(maxBins, surfSnaps[0].bins);
        for (int b = 0; b < bottomBins; ++b) {
            bottomSum += static_cast<double>(deposits[static_cast<size_t>(b)]) * 0.001;
        }
        if (surfCount > 1) {
            const int windowBins = std::min(maxBins, surfSnaps[1].bins);
            for (int b = 0; b < windowBins; ++b) {
                windowSum += static_cast<double>(
                                 deposits[static_cast<size_t>(maxBins) + static_cast<size_t>(b)]) *
                             0.001;
            }
        }
        outBottom = bottomSum;
        outWindow = windowSum;
        return err == 0;
    };

    double gpu1Bottom = 0.0;
    double gpu1Window = 0.0;
    double gpu2Bottom = 0.0;
    double gpu2Window = 0.0;
    // First variant relies on the shader's default layer mask and boost uniforms, which must
    // match the CPU defaults. Second variant overrides the boost uniform for windowSnowBoost=2.0.
    const bool ok1 = runGpu(true, 1.0f, gpu1Bottom, gpu1Window);
    const bool ok2 = runGpu(false, 2.0f, gpu2Bottom, gpu2Window);
    pDeleteProgram(simProgram);
    ctx.doneCurrent();

    QVERIFY2(ok1 && ok2, "Compute dispatch produced a GL error");
    QVERIFY2(cpu1.first > 1.0 && cpu1.second > 1.0, "Expected CPU deposits on both surfaces");
    QVERIFY2(gpu1Bottom > 1.0 && gpu1Window > 1.0, "Expected compute deposits on both surfaces");

    auto relDiff = [](double a, double b) {
        return std::abs(a - b) / std::max(1e-6, 0.5 * (a + b));
    };
    QVERIFY2(relDiff(gpu1Bottom, cpu1.first) <= 0.05,
             qPrintable(QStringLiteral("Bottom deposit parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpu1.first, 0, 'f', 3)
                            .arg(gpu1Bottom, 0, 'f', 3)));
    QVERIFY2(relDiff(gpu1Window, cpu1.second) <= 0.05,
             qPrintable(QStringLiteral("Window deposit parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpu1.second, 0, 'f', 3)
                            .arg(gpu1Window, 0, 'f', 3)));
    QVERIFY2(relDiff(gpu2Window, cpu2.second) <= 0.05,
             qPrintable(QStringLiteral("Window boost=2 parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpu2.second, 0, 'f', 3)
                            .arg(gpu2Window, 0, 'f', 3)));
    const double boostRatio = gpu2Window / std::max(1e-6, gpu1Window);
    QVERIFY2(std::abs(boostRatio - 2.0) <= 0.10,
             qPrintable(QStringLiteral("Compute window deposit boost ratio %1 (1.0=%2, 2.0=%3)")
                            .arg(boostRatio, 0, 'f', 3)
                            .arg(gpu1Window, 0, 'f', 3)
                            .arg(gpu2Window, 0, 'f', 3)));
}

void TestLinuxSnow::testCursorShoveTrenchAndConservation()
{
    SnowSimulation sim;
    sim.setSeed(24680u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f; // isolate shove from warm-cursor melt
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;
    cfg.cursorAccumulationEnabled = true;
    cfg.cursorShoveEnabled = true;
    cfg.cursorShoveForce = 1.0f;
    sim.applyConfig(cfg);
    sim.setDensityScale(0.2f); // 50 flakes: keep stray deposits negligible

    QVERIFY(!sim.surfaces().empty());
    const std::vector<float> initialHeights = sim.surfaces()[0].heights;
    const float bottomY = sim.surfaces()[0].localY;
    QVERIFY2(initialHeights.size() >= 400, "Expected seeded bottom pile row");

    double initialTotal = 0.0;
    for (float h : initialHeights) {
        initialTotal += static_cast<double>(h);
    }
    QVERIFY2(initialTotal > 100.0, "Expected a non-trivial seeded pile");

    auto rangeMean = [](const std::vector<float> &h, int b0, int b1) {
        double sum = 0.0;
        int count = 0;
        for (int b = b0; b < b1 && b < static_cast<int>(h.size()); ++b) {
            sum += static_cast<double>(h[static_cast<size_t>(b)]);
            ++count;
        }
        return count > 0 ? static_cast<float>(sum / count) : 0.0f;
    };
    const int trailB0 = 300 / SnowSimulation::kBinWidthPx;
    const int trailB1 = 520 / SnowSimulation::kBinWidthPx;
    const float trailBefore = rangeMean(initialHeights, trailB0, trailB1);
    QVERIFY2(trailBefore > 0.5f, "Expected seeded snow inside the sweep swath");

    const float cursorY = bottomY - 2.0f;
    const float startX = 260.0f;
    constexpr int kStepPx = 10;
    constexpr int kFrames = 32;
    sim.setCursorGlobal(QPointF(startX, cursorY));
    GlobalSleighState sleigh;
    for (int f = 0; f < kFrames; ++f) {
        sim.setCursorGlobal(
            QPointF(startX + static_cast<float>(f + 1) * static_cast<float>(kStepPx), cursorY));
        sim.step(1.0f / 60.0f, sleigh);
    }

    const std::vector<float> afterHeights = sim.surfaces()[0].heights;
    double afterTotal = 0.0;
    for (float h : afterHeights) {
        afterTotal += static_cast<double>(h);
    }
    const float trailAfter = rangeMean(afterHeights, trailB0, trailB1);
    const double totalRelDiff =
        std::abs(afterTotal - initialTotal) / std::max(1e-6, initialTotal);
    QVERIFY2(totalRelDiff <= 0.02,
             qPrintable(QStringLiteral("Cursor shove changed total pile height by %1%% "
                                       "(before=%2, after=%3)")
                            .arg(totalRelDiff * 100.0, 0, 'f', 3)
                            .arg(initialTotal, 0, 'f', 3)
                            .arg(afterTotal, 0, 'f', 3)));
    QVERIFY2(trailAfter < trailBefore * 0.85f,
             qPrintable(QStringLiteral("Expected a trench in the sweep swath: "
                                       "beforeMean=%1, afterMean=%2")
                            .arg(trailBefore, 0, 'f', 3)
                            .arg(trailAfter, 0, 'f', 3)));
}

void TestLinuxSnow::testComputeCursorShoveParity()
{
    QSurfaceFormat fmt;
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    QOpenGLContext ctx;
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    const QSurfaceFormat actualFmt = ctx.format();
    if (actualFmt.majorVersion() < 4 ||
        (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    QOffscreenSurface surface;
    surface.setFormat(actualFmt);
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();
    using GlGenTexturesFn = void (*)(GLsizei, GLuint *);
    using GlBindTextureFn = void (*)(GLenum, GLuint);
    using GlTexStorage2DFn = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    using GlBindImageTextureFn = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);

    auto pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
    auto pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
    auto pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
    auto pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
    auto pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
    auto pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
    auto pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
    auto pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
    auto pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
    auto pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
    auto pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
    auto pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
    auto pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
    auto pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
    auto pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
    auto pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
    auto pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
    auto pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
    auto pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
    auto pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
    auto pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
    auto pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
    auto pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
    auto pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
    auto pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
    auto pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
    auto pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
    auto pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");
    auto pGenTextures = glProc<GlGenTexturesFn>(&ctx, "glGenTextures");
    auto pBindTexture = glProc<GlBindTextureFn>(&ctx, "glBindTexture");
    auto pTexStorage2D = glProc<GlTexStorage2DFn>(&ctx, "glTexStorage2D");
    auto pBindImageTexture = glProc<GlBindImageTextureFn>(&ctx, "glBindImageTexture");
    auto pDeleteTextures = glProc<GlDeleteTexturesFn>(&ctx, "glDeleteTextures");

    if (!pCreateShader || !pShaderSource || !pCompileShader || !pGetShaderiv ||
        !pGetShaderInfoLog || !pDeleteShader || !pCreateProgram || !pAttachShader ||
        !pLinkProgram || !pGetProgramiv || !pGetProgramInfoLog || !pDeleteProgram ||
        !pUseProgram || !pGetUniformLocation || !pUniform1i || !pUniform1ui ||
        !pUniform1f || !pUniform2f || !pGenBuffers || !pBindBuffer || !pBufferData ||
        !pBindBufferBase || !pGetBufferSubData || !pDeleteBuffers || !pDispatchCompute ||
        !pMemoryBarrier || !pFinish || !pGetError || !pGenTextures || !pBindTexture ||
        !pTexStorage2D || !pBindImageTexture || !pDeleteTextures) {
        ctx.doneCurrent();
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlCompileStatus = 0x8B81;
    constexpr GLenum kGlLinkStatus = 0x8B82;
    constexpr GLenum kGlShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kGlShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kGlDynamicDraw = 0x88E8;
    constexpr GLenum kGlTexture2d = 0x0DE1;
    constexpr GLenum kGlRg32f = 0x8230;
    constexpr GLenum kGlReadOnly = 0x88B8;
    constexpr GLenum kGlWriteOnly = 0x88B9;

    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    const QString accumShaderPath = QDir(thisFile.absolutePath())
                                        .absoluteFilePath(QStringLiteral("../resources/shaders/snow_accum.comp"));
    QFile shaderFile(accumShaderPath);
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("Failed to open %1").arg(accumShaderPath)));
    const QByteArray source = shaderFile.readAll();
    const char *sourcePtr = source.constData();
    const GLuint shader = pCreateShader(kGlComputeShader);
    pShaderSource(shader, 1, &sourcePtr, nullptr);
    pCompileShader(shader);
    GLint compileStatus = 0;
    pGetShaderiv(shader, kGlCompileStatus, &compileStatus);
    if (compileStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetShaderInfoLog(shader, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp compile failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }
    const GLuint program = pCreateProgram();
    pAttachShader(program, shader);
    pLinkProgram(program);
    pDeleteShader(shader);
    GLint linkStatus = 0;
    pGetProgramiv(program, kGlLinkStatus, &linkStatus);
    if (linkStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetProgramInfoLog(program, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp link failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }

    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;
    cfg.cursorShoveEnabled = true;
    cfg.cursorShoveForce = 1.0f;

    SnowSimulation cpuSim;
    cpuSim.setSeed(13579u);
    cpuSim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    cpuSim.applyConfig(cfg);
    cpuSim.setDensityScale(0.2f);

    QVERIFY(!cpuSim.surfaces().empty());
    const std::vector<float> seedHeights = cpuSim.surfaces()[0].heights;
    const int bins = static_cast<int>(seedHeights.size());
    const int maxBins = std::max(bins, 1);
    const float bottomY = cpuSim.surfaces()[0].localY;
    QVERIFY2(bins >= 400, "Expected seeded bottom pile row");

    struct ShoveFrame {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float motion = 0.0f;
        bool active = false;
    };
    constexpr float kFrameDt = 1.0f / 60.0f;
    const float cursorY = bottomY - 2.0f;
    const float startX = 260.0f;
    constexpr int kStepPx = 10;
    constexpr int kFrames = 32;

    std::vector<ShoveFrame> frames;
    frames.reserve(kFrames);
    cpuSim.setCursorGlobal(QPointF(startX, cursorY));
    GlobalSleighState sleigh;
    for (int f = 0; f < kFrames; ++f) {
        cpuSim.setCursorGlobal(
            QPointF(startX + static_cast<float>(f + 1) * static_cast<float>(kStepPx), cursorY));
        bool queriedActive = false;
        float qx = 0.0f, qy = 0.0f, qvx = 0.0f, qvy = 0.0f;
        cpuSim.queryCursorState(queriedActive, qx, qy, qvx, qvy);
        ShoveFrame frame;
        frame.x = qx;
        frame.y = qy;
        // SnowSimulation::step / stepGpuAux decay cursor velocity and motion strength
        // before relaxSurfaces / the GPU accum dispatch read them.
        frame.vx = qvx * std::exp(-6.0f * kFrameDt);
        frame.vy = qvy * std::exp(-6.0f * kFrameDt);
        frame.motion = cpuSim.cursorMotionStrength() * std::exp(-5.5f * kFrameDt);
        frame.active = cpuSim.hasCursorOnScreen();
        frames.push_back(frame);
        cpuSim.step(kFrameDt, sleigh);
    }
    const std::vector<float> cpuHeights = cpuSim.surfaces()[0].heights;

    auto rangeMean = [](const std::vector<float> &h, int b0, int b1) {
        double sum = 0.0;
        int count = 0;
        for (int b = b0; b < b1 && b < static_cast<int>(h.size()); ++b) {
            sum += static_cast<double>(h[static_cast<size_t>(b)]);
            ++count;
        }
        return count > 0 ? static_cast<float>(sum / count) : 0.0f;
    };
    auto totalHeight = [](const std::vector<float> &h) {
        double sum = 0.0;
        for (float v : h) {
            sum += static_cast<double>(v);
        }
        return sum;
    };

    // GPU accum pass: seed the bottom row with the same CPU-seeded pile and replay the
    // recorded cursor sweep using the new shove uniforms.
    GpuSurfaceRaw gsurf{};
    gsurf.rect[0] = 0.0f;
    gsurf.rect[1] = bottomY;
    gsurf.rect[2] = 1920.0f;
    gsurf.rect[3] = bottomY;
    gsurf.meta[0] = bins;
    gsurf.meta[1] = 1;
    gsurf.meta[2] = 0;
    gsurf.meta[3] = 0;

    const size_t totalCells = static_cast<size_t>(maxBins);
    std::vector<float> heights(totalCells * 2, 0.0f);
    for (int b = 0; b < bins; ++b) {
        heights[static_cast<size_t>(b) * 2 + 0] = seedHeights[static_cast<size_t>(b)];
    }
    std::vector<GLuint> deposits(totalCells, 0u);
    std::vector<float> visibility(totalCells, 1.0f);
    std::vector<float> backupHeights(totalCells * 2, 0.0f);
    std::vector<GLuint> backupDeposits(totalCells, 0u);

    GLuint buffers[6] = {};
    pGenBuffers(6, buffers);
    pBindBuffer(kGlShaderStorageBuffer, buffers[0]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(sizeof(GpuSurfaceRaw)),
                &gsurf,
                kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                deposits.data(),
                kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                heights.data(),
                kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                visibility.data(),
                kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[4]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                backupHeights.data(),
                kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[5]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                backupDeposits.data(),
                kGlDynamicDraw);
    for (GLuint i = 0; i < 6; ++i) {
        pBindBufferBase(kGlShaderStorageBuffer, 2 + i, buffers[i]);
    }

    GLuint heightTex = 0;
    pGenTextures(1, &heightTex);
    pBindTexture(kGlTexture2d, heightTex);
    pTexStorage2D(kGlTexture2d, 1, kGlRg32f, maxBins, 1);
    pBindImageTexture(0, heightTex, 0, 0, 0, kGlWriteOnly, kGlRg32f);

    pUseProgram(program);
    auto u = [&](const char *name) { return pGetUniformLocation(program, name); };
    pUniform1i(u("uSurfaceCount"), 1);
    pUniform1i(u("uMaxBins"), maxBins);
    pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
    pUniform1f(u("uTime"), 0.0f);
    pUniform1f(u("uTimeWindBase"), 0.0f);
    pUniform1f(u("uWindStrength"), 0.0f);
    pUniform1f(u("uMeltStep"), 0.0f);
    pUniform1f(u("uWindowMeltScale"), cfg.windowMeltScale);
    pUniform1f(u("uGustFactor"), 0.0f);
    pUniform1f(u("uAccumLimit"), cfg.accumulationHeightLimit);
    pUniform1i(u("uCursorActive"), 1);
    pUniform1f(u("uPlowRadius"), 0.0f);
    pUniform1f(u("uCursorShoveForce"), cfg.cursorShoveForce);
    pUniform1i(u("uCursorShoveEnabled"), cfg.cursorShoveEnabled ? 1 : 0);
    pUniform1ui(u("uAvalancheRowBits"), 0u);
    pUniform1i(u("uForceStore"), 0);
    pUniform1i(u("uExtraDepositCount"), 0);

    const GLuint groups = static_cast<GLuint>((maxBins + 127) / 128);
    for (const ShoveFrame &frame : frames) {
        pUniform1f(u("uDt"), kFrameDt);
        pUniform1i(u("uCursorActive"), frame.active ? 1 : 0);
        pUniform2f(u("uCursorPos"), frame.x, frame.y);
        pUniform2f(u("uCursorVel"), frame.vx, frame.vy);
        pUniform1f(u("uCursorMotionStrength"), frame.motion);
        pUniform1i(u("uPass"), 0);
        pDispatchCompute(groups, 1, 1);
        pMemoryBarrier(kGlShaderStorageBarrierBit);
        pUniform1i(u("uPass"), 1);
        pDispatchCompute(groups, 1, 1);
        pMemoryBarrier(kGlShaderStorageBarrierBit);
    }
    pFinish();
    pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
    pGetBufferSubData(kGlShaderStorageBuffer, 0,
                      static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                      heights.data());
    pBindBuffer(kGlShaderStorageBuffer, 0);
    const GLenum err = pGetError();
    pBindImageTexture(0, 0, 0, 0, 0, kGlReadOnly, kGlRg32f);
    pDeleteTextures(1, &heightTex);
    pDeleteBuffers(6, buffers);
    pDeleteProgram(program);
    ctx.doneCurrent();

    QVERIFY2(err == 0, qPrintable(QStringLiteral("Compute accum dispatch GL error: %1").arg(err)));

    std::vector<float> gpuHeights(static_cast<size_t>(bins), 0.0f);
    for (int b = 0; b < bins; ++b) {
        gpuHeights[static_cast<size_t>(b)] = heights[static_cast<size_t>(b) * 2 + 0];
    }

    const int trailB0 = 300 / SnowSimulation::kBinWidthPx;
    const int trailB1 = 520 / SnowSimulation::kBinWidthPx;
    const double initialTotal = totalHeight(seedHeights);
    const double cpuTotal = totalHeight(cpuHeights);
    const double gpuTotal = totalHeight(gpuHeights);
    const double cpuRelDiff = std::abs(cpuTotal - initialTotal) / std::max(1e-6, initialTotal);
    const double gpuRelDiff = std::abs(gpuTotal - initialTotal) / std::max(1e-6, initialTotal);
    QVERIFY2(cpuRelDiff <= 0.02,
             qPrintable(QStringLiteral("CPU shove total height drift %1%% (before=%2, after=%3)")
                            .arg(cpuRelDiff * 100.0, 0, 'f', 3)
                            .arg(initialTotal, 0, 'f', 3)
                            .arg(cpuTotal, 0, 'f', 3)));
    QVERIFY2(gpuRelDiff <= 0.02,
             qPrintable(QStringLiteral("GPU shove total height drift %1%% (before=%2, after=%3)")
                            .arg(gpuRelDiff * 100.0, 0, 'f', 3)
                            .arg(initialTotal, 0, 'f', 3)
                            .arg(gpuTotal, 0, 'f', 3)));

    const float trailBefore = rangeMean(seedHeights, trailB0, trailB1);
    const float cpuTrailAfter = rangeMean(cpuHeights, trailB0, trailB1);
    const float gpuTrailAfter = rangeMean(gpuHeights, trailB0, trailB1);
    QVERIFY2(trailBefore > 0.5f, "Expected seeded snow inside the sweep swath");
    QVERIFY2(cpuTrailAfter < trailBefore * 0.85f,
             qPrintable(QStringLiteral("CPU trench missing: before=%1 after=%2")
                            .arg(trailBefore, 0, 'f', 3)
                            .arg(cpuTrailAfter, 0, 'f', 3)));
    QVERIFY2(gpuTrailAfter < trailBefore * 0.85f,
             qPrintable(QStringLiteral("GPU trench missing: before=%1 after=%2")
                            .arg(trailBefore, 0, 'f', 3)
                            .arg(gpuTrailAfter, 0, 'f', 3)));
    const float cpuTrenchFrac = (trailBefore - cpuTrailAfter) / trailBefore;
    const float gpuTrenchFrac = (trailBefore - gpuTrailAfter) / trailBefore;
    QVERIFY2(std::abs(cpuTrenchFrac - gpuTrenchFrac) <= 0.20f,
             qPrintable(QStringLiteral("CPU/GPU trench parity mismatch: cpu=%1 gpu=%2 "
                                       "(before=%3, cpuAfter=%4, gpuAfter=%5)")
                            .arg(cpuTrenchFrac, 0, 'f', 3)
                            .arg(gpuTrenchFrac, 0, 'f', 3)
                            .arg(trailBefore, 0, 'f', 3)
                            .arg(cpuTrailAfter, 0, 'f', 3)
                            .arg(gpuTrailAfter, 0, 'f', 3)));
}

void TestLinuxSnow::testConfigV12FeatureKeysRoundtrip()
{
    const SnowConfig defaults;
    QCOMPARE(defaults.idleFpsCap, 30);

    // Dynamic weather defaults
    QCOMPARE(defaults.weatherCycleEnabled, false);
    QCOMPARE(defaults.weatherCyclePeriodMin, 20);
    QVERIFY(std::abs(defaults.weatherIntensityScale - 1.0f) < 1e-5f);
    QCOMPARE(defaults.weatherAllowBlizzard, true);
    // Mouse defaults
    QCOMPARE(defaults.cursorShoveEnabled, true);
    QVERIFY(std::abs(defaults.cursorShoveForce - 1.0f) < 1e-5f);
    QCOMPARE(defaults.cursorMeltEnabled, false);
    SnowConfig both = defaults;
    both.cursorShoveEnabled = true;
    both.cursorMeltEnabled = true;
    both.clamp();
    QCOMPARE(both.cursorShoveEnabled, true);
    QCOMPARE(both.cursorMeltEnabled, false);
    // Window piling defaults
    QVERIFY(std::abs(defaults.windowSnowBoost - 1.0f) < 1e-5f);
    QVERIFY(std::abs(defaults.windowMeltScale - 0.65f) < 1e-5f);
    QCOMPARE(defaults.windowSlideEnabled, true);
    QVERIFY(std::abs(defaults.windowSlideScale - 1.0f) < 1e-5f);
    // Snowball defaults
    QCOMPARE(defaults.snowballEnabled, false);
    QVERIFY(std::abs(defaults.snowballScale - 1.0f) < 1e-5f);
    QVERIFY(std::abs(defaults.snowballThrowSpeed - 1.0f) < 1e-5f);
    QCOMPARE(defaults.snowballCooldownMs, 400);
    QCOMPARE(defaults.snowballArmTimeoutSec, 10);
    // Adaptive quality defaults
    QCOMPARE(defaults.adaptiveQualityEnabled, false);
    QVERIFY(std::abs(defaults.adaptiveQualityMinScale - 0.45f) < 1e-5f);
    QVERIFY(std::abs(defaults.adaptiveQualitySensitivity - 1.0f) < 1e-5f);
    // Real weather defaults
    QCOMPARE(defaults.weatherSyncEnabled, false);
    QVERIFY(defaults.weatherLatitude.isEmpty());
    QVERIFY(defaults.weatherLongitude.isEmpty());
    QCOMPARE(defaults.weatherAutoLocate, false);
    QCOMPARE(defaults.weatherSyncIntervalMin, 30);
    QVERIFY(std::abs(defaults.weatherInfluence - 1.0f) < 1e-5f);

    // clamp() enforces the documented lower bounds.
    SnowConfig low = defaults;
    low.weatherCyclePeriodMin = -10;
    low.weatherIntensityScale = 0.0f;
    low.cursorShoveForce = 0.0f;
    low.windowSnowBoost = 0.0f;
    low.windowMeltScale = 0.0f;
    low.windowSlideScale = 0.0f;
    low.snowballScale = 0.0f;
    low.snowballThrowSpeed = 0.0f;
    low.snowballCooldownMs = 1;
    low.snowballArmTimeoutSec = 1;
    low.adaptiveQualityMinScale = 0.0f;
    low.adaptiveQualitySensitivity = 0.0f;
    low.weatherSyncIntervalMin = 1;
    low.weatherInfluence = 0.0f;
    low.clamp();
    QCOMPARE(low.weatherCyclePeriodMin, 5);
    QCOMPARE(low.weatherIntensityScale, 0.5f);
    QCOMPARE(low.cursorShoveForce, 0.2f);
    QCOMPARE(low.windowSnowBoost, 0.5f);
    QCOMPARE(low.windowMeltScale, 0.3f);
    QCOMPARE(low.windowSlideScale, 0.5f);
    QCOMPARE(low.snowballScale, 0.5f);
    QCOMPARE(low.snowballThrowSpeed, 0.5f);
    QCOMPARE(low.snowballCooldownMs, 100);
    QCOMPARE(low.snowballArmTimeoutSec, 5);
    QCOMPARE(low.adaptiveQualityMinScale, 0.3f);
    QCOMPARE(low.adaptiveQualitySensitivity, 0.5f);
    QCOMPARE(low.weatherSyncIntervalMin, 15);
    QCOMPARE(low.weatherInfluence, 0.2f);

    // clamp() enforces the documented upper bounds.
    SnowConfig high = defaults;
    high.weatherCyclePeriodMin = 999;
    high.weatherIntensityScale = 99.0f;
    high.cursorShoveForce = 99.0f;
    high.windowSnowBoost = 99.0f;
    high.windowMeltScale = 99.0f;
    high.windowSlideScale = 99.0f;
    high.snowballScale = 99.0f;
    high.snowballThrowSpeed = 99.0f;
    high.snowballCooldownMs = 99999;
    high.snowballArmTimeoutSec = 999;
    high.adaptiveQualityMinScale = 99.0f;
    high.adaptiveQualitySensitivity = 99.0f;
    high.weatherSyncIntervalMin = 999;
    high.weatherInfluence = 99.0f;
    high.clamp();
    QCOMPARE(high.weatherCyclePeriodMin, 60);
    QCOMPARE(high.weatherIntensityScale, 2.0f);
    QCOMPARE(high.cursorShoveForce, 2.0f);
    QCOMPARE(high.windowSnowBoost, 3.0f);
    QCOMPARE(high.windowMeltScale, 1.0f);
    QCOMPARE(high.windowSlideScale, 2.0f);
    QCOMPARE(high.snowballScale, 2.0f);
    QCOMPARE(high.snowballThrowSpeed, 2.0f);
    QCOMPARE(high.snowballCooldownMs, 2000);
    QCOMPARE(high.snowballArmTimeoutSec, 60);
    QCOMPARE(high.adaptiveQualityMinScale, 1.0f);
    QCOMPARE(high.adaptiveQualitySensitivity, 2.0f);
    QCOMPARE(high.weatherSyncIntervalMin, 180);
    QCOMPARE(high.weatherInfluence, 2.0f);

    // JSON round-trip preserves every new Config v12 key.
    SnowConfig cfg = defaults;
    cfg.weatherCycleEnabled = true;
    cfg.weatherCyclePeriodMin = 47;
    cfg.weatherIntensityScale = 1.35f;
    cfg.weatherAllowBlizzard = false;
    cfg.cursorShoveEnabled = false;
    cfg.cursorShoveForce = 1.65f;
    cfg.windowSnowBoost = 2.25f;
    cfg.windowMeltScale = 0.55f;
    cfg.windowSlideEnabled = false;
    cfg.windowSlideScale = 1.45f;
    cfg.snowballEnabled = true;
    cfg.snowballScale = 1.3f;
    cfg.snowballThrowSpeed = 1.7f;
    cfg.snowballCooldownMs = 850;
    cfg.snowballArmTimeoutSec = 24;
    cfg.adaptiveQualityEnabled = true;
    cfg.adaptiveQualityMinScale = 0.62f;
    cfg.adaptiveQualitySensitivity = 1.4f;
    cfg.weatherSyncEnabled = true;
    cfg.weatherLatitude = QStringLiteral("52.5200");
    cfg.weatherLongitude = QStringLiteral("13.4050");
    cfg.weatherAutoLocate = true;
    cfg.weatherSyncIntervalMin = 75;
    cfg.weatherInfluence = 1.55f;
    cfg.idleFpsCap = 45;

    const QJsonObject obj = cfg.toJsonObject();
    QCOMPARE(obj.value(QStringLiteral("configVersion")).toInt(), SnowConfig::kConfigVersion);
    const QStringList newKeys = {
        QStringLiteral("weatherCycleEnabled"),
        QStringLiteral("weatherCyclePeriodMin"),
        QStringLiteral("weatherIntensityScale"),
        QStringLiteral("weatherAllowBlizzard"),
        QStringLiteral("cursorShoveEnabled"),
        QStringLiteral("cursorShoveForce"),
        QStringLiteral("windowSnowBoost"),
        QStringLiteral("windowMeltScale"),
        QStringLiteral("windowSlideEnabled"),
        QStringLiteral("windowSlideScale"),
        QStringLiteral("snowballEnabled"),
        QStringLiteral("snowballScale"),
        QStringLiteral("snowballThrowSpeed"),
        QStringLiteral("snowballCooldownMs"),
        QStringLiteral("snowballArmTimeoutSec"),
        QStringLiteral("adaptiveQualityEnabled"),
        QStringLiteral("adaptiveQualityMinScale"),
        QStringLiteral("adaptiveQualitySensitivity"),
        QStringLiteral("weatherSyncEnabled"),
        QStringLiteral("weatherLatitude"),
        QStringLiteral("weatherLongitude"),
        QStringLiteral("weatherAutoLocate"),
        QStringLiteral("weatherSyncIntervalMin"),
        QStringLiteral("weatherInfluence")};
    for (const QString &key : newKeys) {
        QVERIFY2(obj.contains(key), qPrintable(QStringLiteral("Missing JSON key: ") + key));
    }

    const SnowConfig rt = SnowConfig::fromJsonObject(obj);
    QCOMPARE(rt.weatherCycleEnabled, true);
    QCOMPARE(rt.weatherCyclePeriodMin, 47);
    QVERIFY(std::abs(rt.weatherIntensityScale - 1.35f) < 1e-4f);
    QCOMPARE(rt.weatherAllowBlizzard, false);
    QCOMPARE(rt.cursorShoveEnabled, false);
    QVERIFY(std::abs(rt.cursorShoveForce - 1.65f) < 1e-4f);
    QVERIFY(std::abs(rt.windowSnowBoost - 2.25f) < 1e-4f);
    QVERIFY(std::abs(rt.windowMeltScale - 0.55f) < 1e-4f);
    QCOMPARE(rt.windowSlideEnabled, false);
    QVERIFY(std::abs(rt.windowSlideScale - 1.45f) < 1e-4f);
    QCOMPARE(rt.snowballEnabled, true);
    QVERIFY(std::abs(rt.snowballScale - 1.3f) < 1e-4f);
    QVERIFY(std::abs(rt.snowballThrowSpeed - 1.7f) < 1e-4f);
    QCOMPARE(rt.snowballCooldownMs, 850);
    QCOMPARE(rt.snowballArmTimeoutSec, 24);
    QCOMPARE(rt.adaptiveQualityEnabled, true);
    QVERIFY(std::abs(rt.adaptiveQualityMinScale - 0.62f) < 1e-4f);
    QVERIFY(std::abs(rt.adaptiveQualitySensitivity - 1.4f) < 1e-4f);
    QCOMPARE(rt.weatherSyncEnabled, true);
    QCOMPARE(rt.weatherLatitude, QStringLiteral("52.5200"));
    QCOMPARE(rt.weatherLongitude, QStringLiteral("13.4050"));
    QCOMPARE(rt.weatherAutoLocate, true);
    QCOMPARE(rt.weatherSyncIntervalMin, 75);
    QVERIFY(std::abs(rt.weatherInfluence - 1.55f) < 1e-4f);
    QCOMPARE(rt.idleFpsCap, 45);
}

void TestLinuxSnow::testConfigV11ToV12Migration()
{
    // A v11 file with the old default idleFpsCap 20 migrates to the v12 default 30,
    // while all missing v12 keys fall back to their defaults.
    QJsonObject v11Default;
    v11Default[QStringLiteral("configVersion")] = 11;
    v11Default[QStringLiteral("idleFpsCap")] = 20;
    const SnowConfig migrated = SnowConfig::fromJsonObject(v11Default);
    QCOMPARE(migrated.idleFpsCap, 30);
    QVERIFY(migrated == SnowConfig{});
    QCOMPARE(migrated.weatherCycleEnabled, false);
    QCOMPARE(migrated.weatherCyclePeriodMin, 20);
    QCOMPARE(migrated.weatherAllowBlizzard, true);
    QCOMPARE(migrated.cursorShoveEnabled, true);
    QCOMPARE(migrated.windowSlideEnabled, true);
    QCOMPARE(migrated.snowballEnabled, false);
    QCOMPARE(migrated.adaptiveQualityEnabled, false);
    QCOMPARE(migrated.weatherSyncEnabled, false);
    QVERIFY(migrated.weatherLatitude.isEmpty());
    QVERIFY(migrated.weatherLongitude.isEmpty());

    // Custom v11 idleFpsCap values are preserved untouched.
    QJsonObject v11Custom;
    v11Custom[QStringLiteral("configVersion")] = 11;
    v11Custom[QStringLiteral("idleFpsCap")] = 45;
    const SnowConfig custom = SnowConfig::fromJsonObject(v11Custom);
    QCOMPARE(custom.idleFpsCap, 45);

    QJsonObject v11Other;
    v11Other[QStringLiteral("configVersion")] = 11;
    v11Other[QStringLiteral("idleFpsCap")] = 15;
    const SnowConfig other = SnowConfig::fromJsonObject(v11Other);
    QCOMPARE(other.idleFpsCap, 15);

    // Once saved as v12, an explicit 20 is a user choice and is preserved.
    QJsonObject v12Explicit;
    v12Explicit[QStringLiteral("configVersion")] = 12;
    v12Explicit[QStringLiteral("idleFpsCap")] = 20;
    const SnowConfig explicit20 = SnowConfig::fromJsonObject(v12Explicit);
    QCOMPARE(explicit20.idleFpsCap, 20);
}

void TestLinuxSnow::testConfigV13FeatureKeysRoundtrip()
{
    const SnowConfig defaults;
    QCOMPARE(SnowConfig::kConfigVersion, 14);
    QCOMPARE(defaults.tintDecorWithAccent, false);
    QVERIFY(std::abs(defaults.accumulationGain - 1.0f) < 1e-5f);
    QCOMPARE(defaults.persistAccumulation, true);
    QVERIFY(std::abs(defaults.autoGustStrength - 1.0f) < 1e-5f);
    QVERIFY(std::abs(defaults.autoGustCooldownSec - 45.0f) < 1e-5f);
    QVERIFY(std::abs(defaults.autoGustDurationSec - 4.2f) < 1e-5f);
    QVERIFY(std::abs(defaults.windowPileHeightLimit - 18.0f) < 1e-5f);

    SnowConfig low = defaults;
    low.accumulationGain = 0.0f;
    low.autoGustStrength = 0.0f;
    low.autoGustCooldownSec = 0.0f;
    low.autoGustDurationSec = 0.0f;
    low.windowPileHeightLimit = -10.0f;
    low.clamp();
    QCOMPARE(low.accumulationGain, 0.35f);
    QCOMPARE(low.autoGustStrength, 0.25f);
    QCOMPARE(low.autoGustCooldownSec, 8.0f);
    QCOMPARE(low.autoGustDurationSec, 1.0f);
    QCOMPARE(low.windowPileHeightLimit, 0.0f);

    SnowConfig high = defaults;
    high.accumulationGain = 99.0f;
    high.autoGustStrength = 99.0f;
    high.autoGustCooldownSec = 9999.0f;
    high.autoGustDurationSec = 999.0f;
    high.windowPileHeightLimit = 9999.0f;
    high.clamp();
    QCOMPARE(high.accumulationGain, 2.5f);
    QCOMPARE(high.autoGustStrength, 2.0f);
    QCOMPARE(high.autoGustCooldownSec, 180.0f);
    QCOMPARE(high.autoGustDurationSec, 10.0f);
    QCOMPARE(high.windowPileHeightLimit, 120.0f);

    SnowConfig cfg = defaults;
    cfg.accumulationGain = 1.75f;
    cfg.persistAccumulation = false;
    cfg.autoGustStrength = 1.6f;
    cfg.autoGustCooldownSec = 75.0f;
    cfg.autoGustDurationSec = 6.5f;
    cfg.windowPileHeightLimit = 42.0f;
    cfg.tintDecorWithAccent = true;

    const QJsonObject obj = cfg.toJsonObject();
    QCOMPARE(obj.value(QStringLiteral("configVersion")).toInt(), 14);
    const QStringList keys = {
        QStringLiteral("accumulationGain"),
        QStringLiteral("persistAccumulation"),
        QStringLiteral("autoGustStrength"),
        QStringLiteral("autoGustCooldownSec"),
        QStringLiteral("autoGustDurationSec"),
        QStringLiteral("windowPileHeightLimit"),
        QStringLiteral("tintDecorWithAccent")};
    for (const QString &key : keys) {
        QVERIFY2(obj.contains(key), qPrintable(QStringLiteral("Missing JSON key: ") + key));
    }

    const SnowConfig rt = SnowConfig::fromJsonObject(obj);
    QVERIFY(std::abs(rt.accumulationGain - 1.75f) < 1e-4f);
    QCOMPARE(rt.persistAccumulation, false);
    QVERIFY(std::abs(rt.autoGustStrength - 1.6f) < 1e-4f);
    QVERIFY(std::abs(rt.autoGustCooldownSec - 75.0f) < 1e-4f);
    QVERIFY(std::abs(rt.autoGustDurationSec - 6.5f) < 1e-4f);
    QVERIFY(std::abs(rt.windowPileHeightLimit - 42.0f) < 1e-4f);
    QCOMPARE(rt.tintDecorWithAccent, true);

    // Check shovel disables warm-cursor melt and melt works only when shovel is off.
    {
        SnowSimulation sim;
        sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
        SnowConfig c;
        c.flakeDensity = 100; c.fallSpeed = 0.2f; c.windStrength = 0.0f;
        c.autoGustsEnabled = false; c.meltRate = 0.0f; c.iciclesEnabled = false;
        c.reindeerEnabled = false; c.windowSnowEnabled = false; c.cursorAccumulationEnabled = false;
        c.cursorShoveEnabled = true; c.cursorMeltEnabled = true;
        sim.applyConfig(c);
        QJsonObject seedSurf;
        seedSurf[QStringLiteral("kind")] = static_cast<int>(SurfaceKind::Bottom);
        seedSurf[QStringLiteral("id")] = sim.surfaces()[0].id;
        seedSurf[QStringLiteral("localX")] = sim.surfaces()[0].localX;
        seedSurf[QStringLiteral("localY")] = sim.surfaces()[0].localY;
        seedSurf[QStringLiteral("width")] = sim.surfaces()[0].width;
        QJsonArray heights;
        for (size_t i = 0; i < sim.surfaces()[0].heights.size(); ++i) heights.append(16.0);
        seedSurf[QStringLiteral("heights")] = heights;
        QJsonObject state;
        state[QStringLiteral("schemaVersion")] = 1;
        state[QStringLiteral("surfaces")] = QJsonArray{seedSurf};
        QCOMPARE(sim.importAccumulationState(state, c), 1);
        sim.setCursorGlobal(QPointF(640.0, sim.surfaces()[0].localY - 8.0));
        GlobalSleighState sl;
        for (int f = 0; f < 30; ++f) sim.step(1.0f / 60.0f, sl);
        const float hShoveOn = sim.surfaces()[0].heights[320];
        QVERIFY2(hShoveOn > 15.5f, qPrintable(QStringLiteral("Melt ran while shovel active: %1").arg(hShoveOn)));

        c.cursorShoveEnabled = false; c.cursorMeltEnabled = true;
        sim.applyConfig(c);
        for (int f = 0; f < 30; ++f) sim.step(1.0f / 60.0f, sl);
        const float hMeltOn = sim.surfaces()[0].heights[320];
        QVERIFY2(hMeltOn < hShoveOn - 1.0f, qPrintable(QStringLiteral("Melt did not reduce pile: %1 -> %2").arg(hShoveOn).arg(hMeltOn)));
    }

    SnowConfig blizzardPreset;
    QVERIFY(SnowConfig::resolvePreset(QStringLiteral("Blizzard"), blizzardPreset));
    QCOMPARE(SnowConfig::mergeWeatherPreset(blizzardPreset, rt).tintDecorWithAccent, true);

    // Missing keys fall back to defaults; out-of-range JSON values clamp.
    QJsonObject missing;
    missing[QStringLiteral("configVersion")] = 13;
    const SnowConfig defaulted = SnowConfig::fromJsonObject(missing);
    QVERIFY(std::abs(defaulted.accumulationGain - defaults.accumulationGain) < 1e-5f);
    QCOMPARE(defaulted.persistAccumulation, defaults.persistAccumulation);
    QVERIFY(std::abs(defaulted.autoGustStrength - defaults.autoGustStrength) < 1e-5f);
    QVERIFY(std::abs(defaulted.autoGustCooldownSec - defaults.autoGustCooldownSec) < 1e-5f);
    QVERIFY(std::abs(defaulted.autoGustDurationSec - defaults.autoGustDurationSec) < 1e-5f);
    QVERIFY(std::abs(defaulted.windowPileHeightLimit - 18.0f) < 1e-5f);
    QCOMPARE(defaulted.tintDecorWithAccent, false);

    QJsonObject outOfRange;
    outOfRange[QStringLiteral("configVersion")] = 13;
    outOfRange[QStringLiteral("accumulationGain")] = 9.0;
    outOfRange[QStringLiteral("autoGustStrength")] = 0.01;
    outOfRange[QStringLiteral("autoGustCooldownSec")] = 999.0;
    outOfRange[QStringLiteral("autoGustDurationSec")] = 0.0;
    outOfRange[QStringLiteral("windowPileHeightLimit")] = 500.0;
    const SnowConfig clamped = SnowConfig::fromJsonObject(outOfRange);
    QCOMPARE(clamped.accumulationGain, 2.5f);
    QCOMPARE(clamped.autoGustStrength, 0.25f);
    QCOMPARE(clamped.autoGustCooldownSec, 180.0f);
    QCOMPARE(clamped.autoGustDurationSec, 1.0f);
    QCOMPARE(clamped.windowPileHeightLimit, 120.0f);
}

void TestLinuxSnow::testConfigV12ToV13Migration()
{
    // A v12 file with the new keys absent loads with neutral v13 defaults while
    // preserving all existing v12 values.
    QJsonObject v12;
    v12[QStringLiteral("configVersion")] = 12;
    v12[QStringLiteral("flakeDensity")] = 900;
    v12[QStringLiteral("idleFpsCap")] = 45;
    v12[QStringLiteral("windowGustRetention")] = 0.42;
    v12[QStringLiteral("weatherCycleEnabled")] = true;
    const SnowConfig migrated = SnowConfig::fromJsonObject(v12);
    QCOMPARE(migrated.flakeDensity, 900);
    QCOMPARE(migrated.idleFpsCap, 45);
    QVERIFY(std::abs(migrated.windowGustRetention - 0.42f) < 1e-4f);
    QCOMPARE(migrated.weatherCycleEnabled, true);

    const SnowConfig defaults;
    QVERIFY(std::abs(migrated.accumulationGain - defaults.accumulationGain) < 1e-5f);
    QCOMPARE(migrated.persistAccumulation, defaults.persistAccumulation);
    QVERIFY(std::abs(migrated.autoGustStrength - defaults.autoGustStrength) < 1e-5f);
    QVERIFY(std::abs(migrated.autoGustCooldownSec - defaults.autoGustCooldownSec) < 1e-5f);
    QVERIFY(std::abs(migrated.autoGustDurationSec - defaults.autoGustDurationSec) < 1e-5f);
    QVERIFY(std::abs(migrated.windowPileHeightLimit - 18.0f) < 1e-5f);
    QCOMPARE(migrated.toJsonObject().value(QStringLiteral("configVersion")).toInt(), 14);
    QCOMPARE(migrated.tintDecorWithAccent, false);

    // A v12 file that already carries v13 keys keeps the explicit values.
    QJsonObject v12WithKeys;
    v12WithKeys[QStringLiteral("configVersion")] = 12;
    v12WithKeys[QStringLiteral("accumulationGain")] = 1.8;
    v12WithKeys[QStringLiteral("persistAccumulation")] = false;
    v12WithKeys[QStringLiteral("autoGustStrength")] = 1.4;
    v12WithKeys[QStringLiteral("autoGustCooldownSec")] = 60.0;
    v12WithKeys[QStringLiteral("autoGustDurationSec")] = 3.0;
    v12WithKeys[QStringLiteral("windowPileHeightLimit")] = 30.0;
    const SnowConfig explicitV13 = SnowConfig::fromJsonObject(v12WithKeys);
    QVERIFY(std::abs(explicitV13.accumulationGain - 1.8f) < 1e-4f);
    QCOMPARE(explicitV13.persistAccumulation, false);
    QVERIFY(std::abs(explicitV13.autoGustStrength - 1.4f) < 1e-4f);
    QVERIFY(std::abs(explicitV13.autoGustCooldownSec - 60.0f) < 1e-4f);
    QVERIFY(std::abs(explicitV13.autoGustDurationSec - 3.0f) < 1e-4f);
    QVERIFY(std::abs(explicitV13.windowPileHeightLimit - 30.0f) < 1e-4f);
}

void TestLinuxSnow::testAccumulationGainScalesCpuDeposits()
{
    struct Deposits {
        double bottom = 0.0;
        double window = 0.0;
    };
    auto measure = [](float gain) {
        SnowSimulation sim;
        sim.setSeed(2468u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.accumulationGain = gain;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("gain-deposit-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();

        GlobalSleighState sleigh;
        constexpr float kDt = 1.0f / 60.0f;
        for (int f = 0; f < 20 * 60; ++f) {
            sim.step(kDt, sleigh);
        }
        Deposits out;
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[0].heights) {
                out.bottom += static_cast<double>(h);
            }
            for (float h : sim.surfaces()[1].heights) {
                out.window += static_cast<double>(h);
            }
        }
        return out;
    };

    const Deposits base = measure(1.0f);
    const Deposits doubled = measure(2.0f);
    QVERIFY2(base.window > 1.0 && base.bottom > 1.0, "Expected baseline CPU deposits");
    const double windowRatio = doubled.window / base.window;
    const double bottomRatio = doubled.bottom / base.bottom;
    QVERIFY2(std::abs(windowRatio - 2.0) <= 0.15,
             qPrintable(QStringLiteral("accumulationGain=2 window deposit ratio %1 (1.0=%2, 2.0=%3)")
                            .arg(windowRatio, 0, 'f', 3)
                            .arg(base.window, 0, 'f', 3)
                            .arg(doubled.window, 0, 'f', 3)));
    QVERIFY2(std::abs(bottomRatio - 2.0) <= 0.15,
             qPrintable(QStringLiteral("accumulationGain=2 bottom deposit ratio %1 (1.0=%2, 2.0=%3)")
                            .arg(bottomRatio, 0, 'f', 3)
                            .arg(base.bottom, 0, 'f', 3)
                            .arg(doubled.bottom, 0, 'f', 3)));
}

void TestLinuxSnow::testWindowPileHeightLimitHonored()
{
    struct DirectResult {
        float maxAll = 0.0f;
        float center = 0.0f;
        float edge = 0.0f;
    };
    auto runDirect = [](float windowLimit) -> DirectResult {
        SnowConfig cfg;
        cfg.accumulationHeightLimit = 24.0f;
        cfg.windowPileHeightLimit = windowLimit;
        cfg.windowSnowEnabled = true;
        cfg.windowSlideEnabled = true;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.flakeDensity = 100;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;

        SnowSimulation sim;
        sim.setSeed(99u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(cfg);
        WindowSurfaceInfo win;
        win.id = QStringLiteral("pile-limit-direct-window");
        win.rect = QRectF(300.0, 240.0, 900.0, 400.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
        DirectResult result;
        if (sim.surfaces().size() < 2) {
            return result;
        }
        const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
        if (bins < 14) {
            return result;
        }
        std::vector<float> heights(static_cast<size_t>(bins), 0.0f);
        for (int b = 12; b < bins - 12; ++b) {
            heights[static_cast<size_t>(b)] = 20.0f;
        }
        heights[0] = 20.0f;
        heights[static_cast<size_t>(bins - 1)] = 20.0f;
        sim.syncGpuHeights(1, heights.data(), bins);

        GlobalSleighState sleigh;
        sim.step(1.0f / 30.0f, sleigh);
        const auto &outHeights = sim.surfaces()[1].heights;
        for (float h : outHeights) {
            result.maxAll = std::max(result.maxAll, h);
        }
        result.center = outHeights[static_cast<size_t>(bins / 2)];
        result.edge = outHeights[0];
        return result;
    };

    const DirectResult limited = runDirect(10.0f);
    const DirectResult inherited = runDirect(0.0f);
    QVERIFY2(limited.maxAll <= 10.001f,
             qPrintable(QStringLiteral("Window pile limit 10 exceeded: %1").arg(limited.maxAll, 0, 'f', 3)));
    QVERIFY2(limited.center > 9.0f && limited.center <= 10.001f,
             qPrintable(QStringLiteral("Window pile limit 10 center not clamped: %1").arg(limited.center, 0, 'f', 3)));
    QVERIFY2(limited.edge <= 0.41f,
             qPrintable(QStringLiteral("Window edge taper did not use limit 10: %1").arg(limited.edge, 0, 'f', 3)));
    QVERIFY2(inherited.center > 15.0f && inherited.center <= 24.001f,
             qPrintable(QStringLiteral("Inherited window limit did not keep taller pile: %1")
                            .arg(inherited.center, 0, 'f', 3)));
    QVERIFY2(inherited.edge > 0.5f && inherited.edge <= 0.97f,
             qPrintable(QStringLiteral("Inherited edge taper mismatch: %1").arg(inherited.edge, 0, 'f', 3)));

    auto runNatural = [](float windowLimit) {
        SnowConfig cfg;
        cfg.accumulationHeightLimit = 24.0f;
        cfg.windowPileHeightLimit = windowLimit;
        cfg.accumulationGain = 2.0f;
        cfg.windowSnowBoost = 3.0f;
        cfg.flakeDensity = 1200;
        cfg.fallSpeed = 2.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowShakeAvalanche = false;

        SnowSimulation sim;
        sim.setSeed(1357u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(cfg);
        WindowSurfaceInfo win;
        win.id = QStringLiteral("pile-limit-natural-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
        GlobalSleighState sleigh;
        constexpr float kDt = 1.0f / 30.0f;
        for (int f = 0; f < 20 * 30; ++f) {
            sim.step(kDt, sleigh);
        }
        float maxH = 0.0f;
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[1].heights) {
                maxH = std::max(maxH, h);
            }
        }
        return maxH;
    };

    const float naturalLimited = runNatural(10.0f);
    const float naturalInherited = runNatural(0.0f);
    QVERIFY2(naturalLimited > 2.0f,
             qPrintable(QStringLiteral("Expected natural window snow at limit 10, got %1")
                            .arg(naturalLimited, 0, 'f', 3)));
    QVERIFY2(naturalLimited <= 10.001f,
             qPrintable(QStringLiteral("Natural window deposit exceeded limit 10: %1")
                            .arg(naturalLimited, 0, 'f', 3)));
    QVERIFY2(naturalInherited > 10.5f && naturalInherited <= 24.001f,
             qPrintable(QStringLiteral("Inherited natural limit did not exceed 10: %1")
                            .arg(naturalInherited, 0, 'f', 3)));
}

void TestLinuxSnow::testAutoGustScheduleDefaultsAndStrength()
{
    struct GustTrace {
        double firstStart = -1.0;
        double firstEnd = -1.0;
        double secondStart = -1.0;
        float firstPeak = 0.0f;
        float maxFactor = 0.0f;
    };
    auto runTrace = [](SnowConfig cfg, double seconds) {
        cfg.flakeDensity = 100;
        cfg.reindeerEnabled = false;
        cfg.meltRate = 0.0f;
        SnowSimulation sim;
        sim.setSeed(2024u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(cfg);
        GlobalSleighState sleigh;
        GustTrace trace;
        constexpr float kDt = 1.0f / 30.0f;
        const int steps = static_cast<int>(std::ceil(seconds / kDt));
        bool active = false;
        bool seenFirst = false;
        bool endedFirst = false;
        bool seenSecond = false;
        double t = 0.0;
        for (int i = 0; i < steps; ++i) {
            sim.step(kDt, sleigh);
            t += static_cast<double>(kDt);
            const float factor = sim.currentGustFactor();
            trace.maxFactor = std::max(trace.maxFactor, factor);
            if (factor > 1e-4f) {
                if (!active) {
                    active = true;
                    if (!seenFirst) {
                        trace.firstStart = t;
                        seenFirst = true;
                    } else if (endedFirst && !seenSecond) {
                        trace.secondStart = t;
                        seenSecond = true;
                    }
                }
                if (seenFirst && !endedFirst) {
                    trace.firstPeak = std::max(trace.firstPeak, factor);
                }
            } else if (active) {
                active = false;
                if (seenFirst && !endedFirst) {
                    trace.firstEnd = t;
                    endedFirst = true;
                }
            }
        }
        return trace;
    };

    // Defaults ship the v14 calmer cadence: first gust at 14 s, 4.2 s duration,
    // then cooldown 45-6+rand*12 (i.e. within the 39..51 s window).
    const GustTrace defaults = runTrace(SnowConfig{}, 80.0);
    QVERIFY2(defaults.firstStart > 13.5 && defaults.firstStart < 14.5,
             qPrintable(QStringLiteral("Unexpected first auto-gust start: %1").arg(defaults.firstStart, 0, 'f', 3)));
    const double defaultDuration = defaults.firstEnd - defaults.firstStart;
    QVERIFY2(std::abs(defaultDuration - 4.2) <= 0.15,
             qPrintable(QStringLiteral("Default auto-gust duration %1 (expected 4.2)")
                            .arg(defaultDuration, 0, 'f', 3)));
    QVERIFY2(defaults.secondStart > defaults.firstEnd, "Expected a second auto gust within 80 s");
    const double defaultCooldown = defaults.secondStart - defaults.firstEnd;
    QVERIFY2(defaultCooldown >= 38.8 && defaultCooldown <= 51.2,
             qPrintable(QStringLiteral("Default auto-gust cooldown %1 outside 39..51 s window")
                            .arg(defaultCooldown, 0, 'f', 3)));
    QVERIFY2(std::abs(defaults.firstPeak - 1.0f) <= 0.05f,
             qPrintable(QStringLiteral("Default auto-gust peak %1").arg(defaults.firstPeak, 0, 'f', 3)));

    // Configured cooldown/duration/strength rebase the schedule and peak.
    SnowConfig custom;
    custom.autoGustCooldownSec = 12.0f;
    custom.autoGustDurationSec = 2.0f;
    custom.autoGustStrength = 1.5f;
    const GustTrace customTrace = runTrace(custom, 50.0);
    const double customDuration = customTrace.firstEnd - customTrace.firstStart;
    QVERIFY2(std::abs(customDuration - 2.0) <= 0.15,
             qPrintable(QStringLiteral("Custom auto-gust duration %1 (expected 2.0)")
                            .arg(customDuration, 0, 'f', 3)));
    const double customCooldown = customTrace.secondStart - customTrace.firstEnd;
    QVERIFY2(customTrace.secondStart > customTrace.firstEnd &&
                 customCooldown >= 5.8 && customCooldown <= 18.2,
             qPrintable(QStringLiteral("Custom auto-gust cooldown %1 outside 6..18 s window")
                            .arg(customCooldown, 0, 'f', 3)));
    QVERIFY2(std::abs(customTrace.firstPeak - 1.5f) <= 0.08f,
             qPrintable(QStringLiteral("Custom auto-gust peak %1 (expected 1.5)")
                            .arg(customTrace.firstPeak, 0, 'f', 3)));

    // A strength of 2.0 doubles the peak gust factor vs 1.0 in the same seeded run.
    SnowConfig strength1;
    strength1.autoGustStrength = 1.0f;
    SnowConfig strength2;
    strength2.autoGustStrength = 2.0f;
    const GustTrace one = runTrace(strength1, 25.0);
    const GustTrace two = runTrace(strength2, 25.0);
    QVERIFY2(one.firstPeak > 0.9f && two.firstPeak > 1.7f,
             qPrintable(QStringLiteral("Gust peaks too low: 1.0=%1 2.0=%2")
                            .arg(one.firstPeak, 0, 'f', 3)
                            .arg(two.firstPeak, 0, 'f', 3)));
    QVERIFY2(std::abs(two.firstPeak - 2.0f * one.firstPeak) <= 0.08f,
             qPrintable(QStringLiteral("Gust strength did not scale peak: 1.0=%1 2.0=%2")
                            .arg(one.firstPeak, 0, 'f', 3)
                            .arg(two.firstPeak, 0, 'f', 3)));
    QVERIFY2(std::abs(two.firstStart - one.firstStart) <= 1e-3,
             "Auto-gust strength must not alter gust timing");
}

void TestLinuxSnow::testAccumulationPersistenceRoundtrip()
{
    SnowConfig cfg;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = true;
    cfg.windowIciclesEnabled = true;
    cfg.reindeerEnabled = false;
    cfg.windowShakeAvalanche = false;

    WindowSurfaceInfo win;
    win.id = QStringLiteral("persist-roundtrip-window");
    win.rect = QRectF(300.0, 220.0, 800.0, 400.0);
    win.stackingOrder = 1;

    SnowSimulation src;
    src.setSeed(111u);
    src.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    src.applyConfig(cfg);
    src.setWindowsGlobal({win});
    src.clearAccumulation();
    QVERIFY(src.surfaces().size() >= 2);
    const int bBins = static_cast<int>(src.surfaces()[0].heights.size());
    std::vector<float> bh(static_cast<size_t>(bBins), 0.0f);
    for (int b = 20; b < 80 && b < bBins; ++b) {
        bh[static_cast<size_t>(b)] = 4.0f;
    }
    src.syncGpuHeights(0, bh.data(), bBins);
    const int wBins = static_cast<int>(src.surfaces()[1].heights.size());
    std::vector<float> wh(static_cast<size_t>(wBins), 0.0f);
    for (int b = 10; b < wBins - 10; ++b) {
        wh[static_cast<size_t>(b)] = 4.0f;
    }
    src.syncGpuHeights(1, wh.data(), wBins);
    GlobalSleighState sleigh;
    src.step(1.0f / 30.0f, sleigh); // grow icicles one frame
    const float icicleBefore = src.surfaces()[1].icicleGrowth;
    QVERIFY2(icicleBefore > 0.0f, "Expected window icicle growth before export");

    // Park a sub-threshold slide bucket plus one live clump.
    src.applyGpuSlideEvents({GpuSlideEvent{1, wBins / 2, 5.0f}}, 0.0f);
    QVERIFY2(!src.clumps().empty(), "Expected exported live clump");
    src.applyGpuSlideEvents({GpuSlideEvent{1, wBins / 3, 1.0f}}, 0.0f);
    QVERIFY2(std::abs(src.bufferedSlideMass() - 1.0f) < 1e-4f,
             "Expected parked slide bucket mass before export");

    const std::vector<float> srcBottomHeights = src.surfaces()[0].heights;
    const std::vector<float> srcWindowHeights = src.surfaces()[1].heights;
    const size_t srcClumpCount = src.clumps().size();
    const float srcClumpMass = src.clumps().front().mass;
    const float srcClumpX = src.clumps().front().x;
    const float srcClumpY = src.clumps().front().y;
    const float srcClumpVx = src.clumps().front().vx;
    const float srcClumpVy = src.clumps().front().vy;

    const QJsonObject state = src.exportAccumulationState();
    QCOMPARE(state.value(QStringLiteral("schemaVersion")).toInt(), 1);
    QVERIFY(state.value(QStringLiteral("screen")).isObject());
    QVERIFY(state.value(QStringLiteral("surfaces")).isArray());
    QVERIFY(state.value(QStringLiteral("clumps")).isArray());

    // Round-trip through JSON text so number formatting is exercised as on disk.
    const QJsonDocument doc(state);
    const QJsonObject parsed = QJsonDocument::fromJson(doc.toJson(QJsonDocument::Compact)).object();
    QVERIFY(!parsed.isEmpty());

    SnowSimulation dst;
    dst.setSeed(111u);
    dst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    dst.applyConfig(cfg);
    dst.setWindowsGlobal({win});
    dst.clearAccumulation();
    const int restored = dst.importAccumulationState(parsed, cfg);
    QVERIFY2(restored >= 2, qPrintable(QStringLiteral("Expected bottom+window restore, got %1").arg(restored)));
    QCOMPARE(static_cast<int>(dst.surfaces().size()), static_cast<int>(src.surfaces().size()));

    QCOMPARE(dst.surfaces()[0].heights.size(), srcBottomHeights.size());
    QCOMPARE(dst.surfaces()[1].heights.size(), srcWindowHeights.size());
    for (size_t i = 0; i < srcBottomHeights.size(); ++i) {
        QVERIFY2(std::abs(dst.surfaces()[0].heights[i] - srcBottomHeights[i]) < 1e-3f,
                 qPrintable(QStringLiteral("Bottom height mismatch at %1: %2 vs %3")
                                .arg(i)
                                .arg(dst.surfaces()[0].heights[i], 0, 'f', 4)
                                .arg(srcBottomHeights[i], 0, 'f', 4)));
    }
    for (size_t i = 0; i < srcWindowHeights.size(); ++i) {
        QVERIFY2(std::abs(dst.surfaces()[1].heights[i] - srcWindowHeights[i]) < 1e-3f,
                 qPrintable(QStringLiteral("Window height mismatch at %1: %2 vs %3")
                                .arg(i)
                                .arg(dst.surfaces()[1].heights[i], 0, 'f', 4)
                                .arg(srcWindowHeights[i], 0, 'f', 4)));
    }
    QVERIFY(dst.surfaces()[0].hasSnow);
    QVERIFY(dst.surfaces()[1].hasSnow);
    QVERIFY(std::abs(dst.surfaces()[1].icicleGrowth - icicleBefore) < 1e-4f);
    QVERIFY2(std::abs(dst.bufferedSlideMass() - 1.0f) < 1e-4f,
             qPrintable(QStringLiteral("Restored parked slide mass %1")
                            .arg(dst.bufferedSlideMass(), 0, 'f', 4)));
    QCOMPARE(dst.clumps().size(), srcClumpCount);
    QVERIFY2(std::abs(dst.clumps().front().mass - srcClumpMass) < 1e-4f, "Restored clump mass mismatch");
    QVERIFY(std::abs(dst.clumps().front().x - srcClumpX) < 1e-3f);
    QVERIFY(std::abs(dst.clumps().front().y - srcClumpY) < 1e-3f);
    QVERIFY(std::abs(dst.clumps().front().vx - srcClumpVx) < 1e-3f);
    QVERIFY(std::abs(dst.clumps().front().vy - srcClumpVy) < 1e-3f);
    QVERIFY(dst.hasAnyAccumulatedSnow());
}

void TestLinuxSnow::testAccumulationPersistenceLimitsAndMatching()
{
    SnowConfig baseCfg;
    baseCfg.accumulationHeightLimit = 40.0f;
    baseCfg.windowSnowEnabled = true;
    baseCfg.windowSlideEnabled = true;
    baseCfg.autoGustsEnabled = false;
    baseCfg.meltRate = 0.0f;
    baseCfg.windStrength = 0.0f;
    baseCfg.flakeDensity = 100;
    baseCfg.cursorAccumulationEnabled = false;
    baseCfg.cursorShoveEnabled = false;
    baseCfg.iciclesEnabled = false;
    baseCfg.reindeerEnabled = false;

    auto makeSurfaceWindows = [](const QString &id, const QRectF &rect) {
        WindowSurfaceInfo w;
        w.id = id;
        w.rect = rect;
        w.stackingOrder = 1;
        return w;
    };

    // Build a source snapshot with bottom + one tall window.
    SnowSimulation src;
    src.setSeed(222u);
    src.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    src.applyConfig(baseCfg);
    const WindowSurfaceInfo storedWin = makeSurfaceWindows(QStringLiteral("win-moved"),
                                                           QRectF(300.0, 200.0, 800.0, 400.0));
    src.setWindowsGlobal({storedWin});
    src.clearAccumulation();
    const int srcBins = static_cast<int>(src.surfaces()[1].heights.size());
    std::vector<float> tallWindow(static_cast<size_t>(srcBins), 0.0f);
    for (int b = 10; b < srcBins - 10; ++b) {
        tallWindow[static_cast<size_t>(b)] = 8.0f;
    }
    src.syncGpuHeights(1, tallWindow.data(), srcBins);
    const double storedWindowMass = 8.0 * static_cast<double>(srcBins - 20);
    const QJsonObject idState = src.exportAccumulationState();

    // 1. id-match priority: stored "win-moved" must restore into the current
    // "win-moved" at its NEW geometry, not into "win-other" sitting at the old geometry.
    SnowSimulation idDst;
    idDst.setSeed(1u);
    idDst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    idDst.applyConfig(baseCfg);
    const WindowSurfaceInfo otherWin = makeSurfaceWindows(QStringLiteral("win-other"),
                                                          QRectF(300.0, 200.0, 800.0, 400.0));
    const WindowSurfaceInfo movedWin = makeSurfaceWindows(QStringLiteral("win-moved"),
                                                          QRectF(500.0, 320.0, 800.0, 400.0));
    idDst.setWindowsGlobal({otherWin, movedWin});
    idDst.clearAccumulation();
    const int restoredById = idDst.importAccumulationState(idState, baseCfg);
    QVERIFY2(restoredById >= 2, "Expected bottom+id-matched window restore");
    int otherIdx = -1;
    int movedIdx = -1;
    for (int i = 1; i < static_cast<int>(idDst.surfaces().size()); ++i) {
        if (idDst.surfaces()[static_cast<size_t>(i)].id == QStringLiteral("win-other")) {
            otherIdx = i;
        } else if (idDst.surfaces()[static_cast<size_t>(i)].id == QStringLiteral("win-moved")) {
            movedIdx = i;
        }
    }
    QVERIFY(otherIdx > 0 && movedIdx > 0);
    double otherTotal = 0.0;
    for (float h : idDst.surfaces()[static_cast<size_t>(otherIdx)].heights) {
        otherTotal += static_cast<double>(h);
    }
    QVERIFY2(otherTotal < 1e-4, "Stored window state was stolen by a non-matching id");
    double movedTotal = 0.0;
    for (float h : idDst.surfaces()[static_cast<size_t>(movedIdx)].heights) {
        movedTotal += static_cast<double>(h);
    }
    QVERIFY2(std::abs(movedTotal - storedWindowMass) <= 1.0,
             qPrintable(QStringLiteral("id-matched restored mass %1 vs stored %2")
                            .arg(movedTotal, 0, 'f', 3)
                            .arg(storedWindowMass, 0, 'f', 3)));
    QVERIFY(idDst.surfaces()[static_cast<size_t>(movedIdx)].hasSnow);

    // 2. Fallback localY+width tolerance match within 2 px when ids differ.
    SnowSimulation srcFallback;
    srcFallback.setSeed(223u);
    srcFallback.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    srcFallback.applyConfig(baseCfg);
    const WindowSurfaceInfo oldIdWin = makeSurfaceWindows(QStringLiteral("old-id"),
                                                          QRectF(300.0, 200.0, 800.0, 400.0));
    srcFallback.setWindowsGlobal({oldIdWin});
    srcFallback.clearAccumulation();
    const int fallbackBins = static_cast<int>(srcFallback.surfaces()[1].heights.size());
    std::vector<float> fallbackHeights(static_cast<size_t>(fallbackBins), 0.0f);
    for (int b = 10; b < fallbackBins - 10; ++b) {
        fallbackHeights[static_cast<size_t>(b)] = 6.0f;
    }
    srcFallback.syncGpuHeights(1, fallbackHeights.data(), fallbackBins);
    const SnowConfig fallbackCfg = [] {
        SnowConfig c;
        c.accumulationHeightLimit = 40.0f;
        c.windowSnowEnabled = true;
        c.windowSlideEnabled = true;
        c.autoGustsEnabled = false;
        c.meltRate = 0.0f;
        c.windStrength = 0.0f;
        c.flakeDensity = 100;
        c.cursorAccumulationEnabled = false;
        c.cursorShoveEnabled = false;
        c.iciclesEnabled = false;
        c.reindeerEnabled = false;
        return c;
    }();
    const QJsonObject fallbackState = srcFallback.exportAccumulationState();

    SnowSimulation fallbackDst;
    fallbackDst.setSeed(2u);
    fallbackDst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    fallbackDst.applyConfig(fallbackCfg);
    const WindowSurfaceInfo newIdWin = makeSurfaceWindows(QStringLiteral("new-id"),
                                                          QRectF(310.0, 201.0, 800.0, 400.0));
    fallbackDst.setWindowsGlobal({newIdWin});
    fallbackDst.clearAccumulation();
    const int restoredByPos = fallbackDst.importAccumulationState(fallbackState, fallbackCfg);
    QVERIFY2(restoredByPos >= 2, "Expected localY+width tolerance restore");
    QVERIFY(fallbackDst.surfaces()[1].hasSnow);
    QVERIFY(fallbackDst.surfaces()[1].heights[fallbackDst.surfaces()[1].heights.size() / 2] > 5.0f);

    // 3. No-match window is skipped entirely; its mass must not land on the taskbar.
    SnowSimulation noMatchSrc;
    noMatchSrc.setSeed(224u);
    noMatchSrc.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    noMatchSrc.applyConfig(baseCfg);
    const WindowSurfaceInfo goneWin = makeSurfaceWindows(QStringLiteral("gone-id"),
                                                         QRectF(300.0, 200.0, 800.0, 400.0));
    noMatchSrc.setWindowsGlobal({goneWin});
    noMatchSrc.clearAccumulation();
    noMatchSrc.syncGpuHeights(0, std::vector<float>(noMatchSrc.surfaces()[0].heights.size(), 0.0f).data(),
                              static_cast<int>(noMatchSrc.surfaces()[0].heights.size()));
    const int goneBins = static_cast<int>(noMatchSrc.surfaces()[1].heights.size());
    std::vector<float> goneHeights(static_cast<size_t>(goneBins), 0.0f);
    for (int b = 10; b < goneBins - 10; ++b) {
        goneHeights[static_cast<size_t>(b)] = 9.0f;
    }
    noMatchSrc.syncGpuHeights(1, goneHeights.data(), goneBins);
    const QJsonObject goneState = noMatchSrc.exportAccumulationState();

    SnowSimulation noMatchDst;
    noMatchDst.setSeed(3u);
    noMatchDst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    noMatchDst.applyConfig(baseCfg);
    const WindowSurfaceInfo unrelatedWin = makeSurfaceWindows(QStringLiteral("unrelated-id"),
                                                              QRectF(300.0, 650.0, 800.0, 400.0));
    noMatchDst.setWindowsGlobal({unrelatedWin});
    noMatchDst.clearAccumulation();
    const int restoredNoMatch = noMatchDst.importAccumulationState(goneState, baseCfg);
    QCOMPARE(restoredNoMatch, 1); // bottom only; gone window skipped
    double unmatchedBottomTotal = 0.0;
    for (float h : noMatchDst.surfaces()[0].heights) {
        unmatchedBottomTotal += static_cast<double>(h);
    }
    double unrelatedTotal = 0.0;
    for (float h : noMatchDst.surfaces()[1].heights) {
        unrelatedTotal += static_cast<double>(h);
    }
    QVERIFY2(unmatchedBottomTotal < 1e-4, "Unmatched window mass leaked onto the taskbar");
    QVERIFY2(unrelatedTotal < 1e-4, "Unrelated window received stored window snow");
    QVERIFY(noMatchDst.clumps().empty());

    // 4. Restore clamps saved heights to the ACTIVE limits instead of discarding the state.
    SnowConfig clampCfg = baseCfg;
    clampCfg.accumulationHeightLimit = 12.0f;
    clampCfg.windowPileHeightLimit = 10.0f;
    SnowSimulation clampDst;
    clampDst.setSeed(4u);
    clampDst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    clampDst.applyConfig(clampCfg);
    clampDst.setWindowsGlobal({storedWin});
    clampDst.clearAccumulation();
    // Source bottom has zero heights; add a tall bottom state so clamping is covered too.
    SnowSimulation tallSrc;
    tallSrc.setSeed(225u);
    tallSrc.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    tallSrc.applyConfig(baseCfg);
    tallSrc.setWindowsGlobal({storedWin});
    tallSrc.clearAccumulation();
    const int tallBBins = static_cast<int>(tallSrc.surfaces()[0].heights.size());
    std::vector<float> tallBottom(static_cast<size_t>(tallBBins), 0.0f);
    for (int b = 20; b < 120 && b < tallBBins; ++b) {
        tallBottom[static_cast<size_t>(b)] = 30.0f;
    }
    tallSrc.syncGpuHeights(0, tallBottom.data(), tallBBins);
    const int tallWBins = static_cast<int>(tallSrc.surfaces()[1].heights.size());
    std::vector<float> tallW(static_cast<size_t>(tallWBins), 0.0f);
    for (int b = 10; b < tallWBins - 10; ++b) {
        tallW[static_cast<size_t>(b)] = 35.0f;
    }
    tallSrc.syncGpuHeights(1, tallW.data(), tallWBins);
    const QJsonObject tallState = tallSrc.exportAccumulationState();

    const int restoredClamped = clampDst.importAccumulationState(tallState, clampCfg);
    QVERIFY2(restoredClamped >= 2, "Expected clamped restore to keep matching surfaces");
    float maxBottom = 0.0f;
    for (float h : clampDst.surfaces()[0].heights) {
        maxBottom = std::max(maxBottom, h);
    }
    float maxWindow = 0.0f;
    for (float h : clampDst.surfaces()[1].heights) {
        maxWindow = std::max(maxWindow, h);
    }
    QVERIFY2(maxBottom <= 12.001f && maxBottom >= 11.5f,
             qPrintable(QStringLiteral("Restored bottom not clamped to 12: %1").arg(maxBottom, 0, 'f', 3)));
    QVERIFY2(maxWindow <= 10.001f && maxWindow >= 9.5f,
             qPrintable(QStringLiteral("Restored window not clamped to 10: %1").arg(maxWindow, 0, 'f', 3)));
}

void TestLinuxSnow::testPersistedWindowSnowNotFlushedToBottom()
{
    SnowConfig cfg;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.windStrength = 0.0f;
    cfg.flakeDensity = 100;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowShakeAvalanche = false;

    WindowSurfaceInfo win;
    win.id = QStringLiteral("persisted-close-window");
    win.rect = QRectF(300.0, 240.0, 800.0, 400.0);
    win.stackingOrder = 1;

    SnowSimulation src;
    src.setSeed(333u);
    src.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    src.applyConfig(cfg);
    src.setWindowsGlobal({win});
    src.clearAccumulation();
    const int bins = static_cast<int>(src.surfaces()[1].heights.size());
    std::vector<float> windowHeights(static_cast<size_t>(bins), 0.0f);
    for (int b = 10; b < bins - 10; ++b) {
        windowHeights[static_cast<size_t>(b)] = 6.0f;
    }
    src.syncGpuHeights(1, windowHeights.data(), bins);
    const QJsonObject saved = src.exportAccumulationState();

    SnowSimulation dst;
    dst.setSeed(334u);
    dst.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    dst.applyConfig(cfg);
    dst.setWindowsGlobal({win});
    dst.clearAccumulation();
    QVERIFY(dst.importAccumulationState(saved, cfg) >= 2);
    QVERIFY(dst.surfaces()[1].hasSnow);
    QVERIFY(dst.clumps().empty());

    double bottomBefore = 0.0;
    for (float h : dst.surfaces()[0].heights) {
        bottomBefore += static_cast<double>(h);
    }
    const double windowBefore = static_cast<double>(bins - 20) * 6.0;
    QVERIFY(windowBefore > 100.0);

    // Closing the window after restore must behave like fresh snow: the window's height
    // state vanishes with it and is NEVER transferred to the taskbar. Only parked slide
    // buffers (empty in this restored state) would be flushed.
    dst.setWindowsGlobal({});
    QCOMPARE(static_cast<int>(dst.surfaces().size()), 1);
    QVERIFY2(dst.clumps().empty(), "Restored window heights spawned clumps on close");
    double bottomAfter = 0.0;
    for (float h : dst.surfaces()[0].heights) {
        bottomAfter += static_cast<double>(h);
    }
    QVERIFY2(std::abs(bottomAfter - bottomBefore) < 1e-3,
             qPrintable(QStringLiteral("Closing restored window dumped snow to taskbar: before=%1 after=%2")
                            .arg(bottomBefore, 0, 'f', 3)
                            .arg(bottomAfter, 0, 'f', 3)));
}

void TestLinuxSnow::testWindowGustRetentionConfigRoundtrip()
{
    const SnowConfig defaults;
    QVERIFY(std::abs(defaults.windowGustRetention - 0.75f) < 1e-5f);

    SnowConfig low = defaults;
    low.windowGustRetention = -0.5f;
    low.clamp();
    QCOMPARE(low.windowGustRetention, 0.0f);

    SnowConfig high = defaults;
    high.windowGustRetention = 2.5f;
    high.clamp();
    QCOMPARE(high.windowGustRetention, 1.0f);

    SnowConfig cfg = defaults;
    cfg.windowGustRetention = 0.42f;
    const QJsonObject obj = cfg.toJsonObject();
    QVERIFY(obj.contains(QStringLiteral("windowGustRetention")));
    QVERIFY(std::abs(obj.value(QStringLiteral("windowGustRetention")).toDouble() - 0.42) < 1e-4);
    const SnowConfig rt = SnowConfig::fromJsonObject(obj);
    QVERIFY(std::abs(rt.windowGustRetention - 0.42f) < 1e-4f);

    // Missing key falls back to the default; out-of-range JSON values clamp.
    QJsonObject missing;
    missing[QStringLiteral("configVersion")] = 12;
    const SnowConfig defaulted = SnowConfig::fromJsonObject(missing);
    QVERIFY(std::abs(defaulted.windowGustRetention - defaults.windowGustRetention) < 1e-5f);

    QJsonObject outOfRange;
    outOfRange[QStringLiteral("configVersion")] = 12;
    outOfRange[QStringLiteral("windowGustRetention")] = 5.0;
    QCOMPARE(SnowConfig::fromJsonObject(outOfRange).windowGustRetention, 1.0f);
    outOfRange[QStringLiteral("windowGustRetention")] = -2.0;
    QCOMPARE(SnowConfig::fromJsonObject(outOfRange).windowGustRetention, 0.0f);
}

void TestLinuxSnow::testWindowGustRetentionDefaultGustParity()
{
    auto medianExposedHeight = [](const AccumSurface &surface) {
        std::vector<float> heights;
        heights.reserve(surface.heights.size());
        const size_t count = std::min(surface.heights.size(), surface.visibility.size());
        for (size_t i = 0; i < count; ++i) {
            if (surface.visibility[i] > 0.5f) {
                heights.push_back(surface.heights[i]);
            }
        }
        if (heights.empty()) {
            return 0.0f;
        }
        const size_t mid = heights.size() / 2;
        std::nth_element(heights.begin(),
                         heights.begin() + static_cast<std::vector<float>::difference_type>(mid),
                         heights.end());
        const float upper = heights[mid];
        if ((heights.size() & 1u) != 0u) {
            return upper;
        }
        const float lower = *std::max_element(
            heights.begin(), heights.begin() + static_cast<std::vector<float>::difference_type>(mid));
        return 0.5f * (lower + upper);
    };

    SnowConfig cfg; // default config: auto gusts ON, tuned windowGustRetention default
    QCOMPARE(cfg.autoGustsEnabled, true);
    QVERIFY(std::abs(cfg.windowGustRetention - 0.75f) < 1e-5f);

    SnowSimulation sim;
    sim.setSeed(12345u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("default-gust-parity-window");
    win.rect = QRectF(480.0, 260.0, 960.0, 520.0); // half the screen width
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    constexpr float kDt = 1.0f / 60.0f;
    constexpr int kSteps = 120 * 60;
    GlobalSleighState sleigh;
    std::vector<float> ratios;
    ratios.reserve(12);
    float lastSampleRatio = 0.0f;
    bool sawStrongGust = false;
    for (int f = 0; f < kSteps; ++f) {
        sim.step(kDt, sleigh);
        if (sim.currentGustFactor() > 0.45f) {
            sawStrongGust = true;
        }
        if ((f + 1) % (60 * 10) == 0) {
            const AccumSurface &bottom = sim.surfaces()[0];
            const AccumSurface &window = sim.surfaces()[1];
            const float bMed = medianExposedHeight(bottom);
            const float wMed = medianExposedHeight(window);
            QVERIFY2(bMed > 0.1f, "Expected visible bottom pile during gust parity run");
            QVERIFY2(wMed > 0.1f, "Expected visible window pile during gust parity run");
            const float ratio = wMed / bMed;
            ratios.push_back(ratio);
            lastSampleRatio = ratio;
        }
    }
    QVERIFY2(sawStrongGust, "Expected at least one auto gust above the erosion threshold in 120 s");
    QCOMPARE(static_cast<int>(ratios.size()), 12);

    std::vector<float> sortedRatios = ratios;
    std::sort(sortedRatios.begin(), sortedRatios.end());
    const float medianRatio = 0.5f * (sortedRatios[5] + sortedRatios[6]);
    QVERIFY2(medianRatio >= 0.45f && medianRatio <= 0.85f,
             qPrintable(QStringLiteral("Default-config gust window/taskbar median ratio %1 "
                                       "(min=%2, max=%3, final=%4)")
                            .arg(medianRatio, 0, 'f', 3)
                            .arg(sortedRatios.front(), 0, 'f', 3)
                            .arg(sortedRatios.back(), 0, 'f', 3)
                            .arg(lastSampleRatio, 0, 'f', 3)));
    QVERIFY2(lastSampleRatio >= 0.30f,
             qPrintable(QStringLiteral("Default-config window pile collapsed at 120 s: ratio=%1")
                            .arg(lastSampleRatio, 0, 'f', 3)));
}

void TestLinuxSnow::testWindowGustRetentionZeroVsOne()
{
    struct GustOutcome {
        double windowTotal = 0.0;
        double bottomTotal = 0.0;
    };
    auto runGust = [](float retention) {
        SnowSimulation sim;
        sim.setSeed(4242u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.windStrength = 1.0f;
        cfg.windMode = 1; // deterministic left -> right gust
        cfg.flakeDensity = 100;
        cfg.fallSpeed = 0.2f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowGustRetention = retention;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("gust-retention-window");
        win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});

        GlobalSleighState sleigh;
        sim.triggerGust();
        constexpr float kDt = 1.0f / 30.0f;
        constexpr int kFrames = 45; // 1.5 s into the 3.8 s gust
        for (int f = 0; f < kFrames; ++f) {
            sim.step(kDt, sleigh);
        }
        GustOutcome outcome;
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[0].heights) {
                outcome.bottomTotal += static_cast<double>(h);
            }
            for (float h : sim.surfaces()[1].heights) {
                outcome.windowTotal += static_cast<double>(h);
            }
        }
        return outcome;
    };

    const GustOutcome zero = runGust(0.0f);
    const GustOutcome one = runGust(1.0f);
    QVERIFY2(zero.windowTotal > 1.0 && one.windowTotal > 1.0, "Expected window snow in both runs");
    QVERIFY2(zero.windowTotal < one.windowTotal * 0.92,
             qPrintable(QStringLiteral("Retention 0.0 should erode window snow more than 1.0 "
                                       "(zero=%1, one=%2)")
                            .arg(zero.windowTotal, 0, 'f', 2)
                            .arg(one.windowTotal, 0, 'f', 2)));
    // The transferred blow-off loss also scales down with retention, so the taskbar receives
    // less snow at retention 1.0.
    QVERIFY2(zero.bottomTotal > one.bottomTotal * 1.02,
             qPrintable(QStringLiteral("Blown-off snow transfer should shrink at retention 1.0 "
                                       "(zero=%1, one=%2)")
                            .arg(zero.bottomTotal, 0, 'f', 2)
                            .arg(one.bottomTotal, 0, 'f', 2)));
}

void TestLinuxSnow::testComputeWindowGustRetentionParity()
{
    QSurfaceFormat fmt;
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    QOpenGLContext ctx;
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    const QSurfaceFormat actualFmt = ctx.format();
    if (actualFmt.majorVersion() < 4 ||
        (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    QOffscreenSurface surface;
    surface.setFormat(actualFmt);
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();
    using GlGenTexturesFn = void (*)(GLsizei, GLuint *);
    using GlBindTextureFn = void (*)(GLenum, GLuint);
    using GlTexStorage2DFn = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    using GlBindImageTextureFn = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);

    auto pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
    auto pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
    auto pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
    auto pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
    auto pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
    auto pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
    auto pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
    auto pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
    auto pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
    auto pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
    auto pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
    auto pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
    auto pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
    auto pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
    auto pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
    auto pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
    auto pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
    auto pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
    auto pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
    auto pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
    auto pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
    auto pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
    auto pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
    auto pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
    auto pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
    auto pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
    auto pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
    auto pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");
    auto pGenTextures = glProc<GlGenTexturesFn>(&ctx, "glGenTextures");
    auto pBindTexture = glProc<GlBindTextureFn>(&ctx, "glBindTexture");
    auto pTexStorage2D = glProc<GlTexStorage2DFn>(&ctx, "glTexStorage2D");
    auto pBindImageTexture = glProc<GlBindImageTextureFn>(&ctx, "glBindImageTexture");
    auto pDeleteTextures = glProc<GlDeleteTexturesFn>(&ctx, "glDeleteTextures");

    if (!pCreateShader || !pShaderSource || !pCompileShader || !pGetShaderiv ||
        !pGetShaderInfoLog || !pDeleteShader || !pCreateProgram || !pAttachShader ||
        !pLinkProgram || !pGetProgramiv || !pGetProgramInfoLog || !pDeleteProgram ||
        !pUseProgram || !pGetUniformLocation || !pUniform1i || !pUniform1ui ||
        !pUniform1f || !pUniform2f || !pGenBuffers || !pBindBuffer || !pBufferData ||
        !pBindBufferBase || !pGetBufferSubData || !pDeleteBuffers || !pDispatchCompute ||
        !pMemoryBarrier || !pFinish || !pGetError || !pGenTextures || !pBindTexture ||
        !pTexStorage2D || !pBindImageTexture || !pDeleteTextures) {
        ctx.doneCurrent();
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlCompileStatus = 0x8B81;
    constexpr GLenum kGlLinkStatus = 0x8B82;
    constexpr GLenum kGlShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kGlShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kGlDynamicDraw = 0x88E8;
    constexpr GLenum kGlTexture2d = 0x0DE1;
    constexpr GLenum kGlRg32f = 0x8230;
    constexpr GLenum kGlReadOnly = 0x88B8;
    constexpr GLenum kGlWriteOnly = 0x88B9;

    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    const QString accumShaderPath = QDir(thisFile.absolutePath())
                                        .absoluteFilePath(QStringLiteral("../resources/shaders/snow_accum.comp"));
    QFile shaderFile(accumShaderPath);
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("Failed to open %1").arg(accumShaderPath)));
    const QByteArray source = shaderFile.readAll();
    const char *sourcePtr = source.constData();
    const GLuint shader = pCreateShader(kGlComputeShader);
    pShaderSource(shader, 1, &sourcePtr, nullptr);
    pCompileShader(shader);
    GLint compileStatus = 0;
    pGetShaderiv(shader, kGlCompileStatus, &compileStatus);
    if (compileStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetShaderInfoLog(shader, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp compile failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }
    const GLuint program = pCreateProgram();
    pAttachShader(program, shader);
    pLinkProgram(program);
    pDeleteShader(shader);
    GLint linkStatus = 0;
    pGetProgramiv(program, kGlLinkStatus, &linkStatus);
    if (linkStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetProgramInfoLog(program, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp link failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }

    SnowConfig baseCfg;
    baseCfg.flakeDensity = 100;
    baseCfg.fallSpeed = 0.2f;
    baseCfg.windStrength = 1.0f;
    baseCfg.windMode = 1; // deterministic left -> right gust
    baseCfg.autoGustsEnabled = false;
    baseCfg.meltRate = 0.0f;
    baseCfg.mouseRepulsionForce = 0.0f;
    baseCfg.cursorAccumulationEnabled = false;
    baseCfg.cursorShoveEnabled = false;
    baseCfg.iciclesEnabled = false;
    baseCfg.reindeerEnabled = false;
    baseCfg.windowSnowEnabled = true;
    baseCfg.accumulationHeightLimit = 24.0f;

    WindowSurfaceInfo win;
    win.id = QStringLiteral("compute-gust-window");
    win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
    win.stackingOrder = 1;

    constexpr float kDt = 1.0f / 30.0f;
    constexpr int kFrames = 45; // 1.5 s into the 3.8 s gust
    struct GustFrame {
        float gust = 0.0f;
        float time = 0.0f;
        float windBase = 0.0f;
    };
    struct CpuOutcome {
        double windowTotal = 0.0;
        double bottomTotal = 0.0;
        std::vector<float> initialBottom;
        std::vector<float> initialWindow;
        std::vector<GustFrame> frames;
        float bottomX = 0.0f;
        float bottomY = 0.0f;
        float bottomW = 0.0f;
        float bottomPrevY = 0.0f;
        float windowX = 0.0f;
        float windowY = 0.0f;
        float windowW = 0.0f;
        float windowPrevY = 0.0f;
        int bottomBins = 0;
        int windowBins = 0;
    };

    auto runCpu = [&](float retention) {
        SnowSimulation sim;
        sim.setSeed(4242u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig c = baseCfg;
        c.windowGustRetention = retention;
        sim.applyConfig(c);
        sim.setWindowsGlobal({win});

        CpuOutcome out;
        if (sim.surfaces().size() >= 2) {
            const AccumSurface &bottom = sim.surfaces()[0];
            const AccumSurface &window = sim.surfaces()[1];
            out.bottomX = bottom.localX;
            out.bottomY = bottom.localY;
            out.bottomW = bottom.width;
            out.bottomPrevY = bottom.prevLocalY;
            out.windowX = window.localX;
            out.windowY = window.localY;
            out.windowW = window.width;
            out.windowPrevY = window.prevLocalY;
            out.bottomBins = static_cast<int>(bottom.heights.size());
            out.windowBins = static_cast<int>(window.heights.size());
            out.initialBottom = bottom.heights;
            out.initialWindow = window.heights;
        }
        sim.triggerGust();
        GlobalSleighState sleigh;
        out.frames.reserve(kFrames);
        for (int f = 0; f < kFrames; ++f) {
            sim.step(kDt, sleigh);
            GustFrame gf;
            gf.gust = sim.currentGustFactor();
            gf.time = sim.shaderTime();
            gf.windBase = sim.currentTimeWindBase();
            out.frames.push_back(gf);
        }
        if (sim.surfaces().size() >= 2) {
            for (float h : sim.surfaces()[0].heights) {
                out.bottomTotal += static_cast<double>(h);
            }
            for (float h : sim.surfaces()[1].heights) {
                out.windowTotal += static_cast<double>(h);
            }
        }
        return out;
    };

    const CpuOutcome cpuDefault = runCpu(SnowConfig{}.windowGustRetention);
    const CpuOutcome cpuZero = runCpu(0.0f);
    QVERIFY2(cpuDefault.bottomBins >= 2 && cpuDefault.windowBins >= 2,
             "Expected bottom and window surfaces");
    QVERIFY2(cpuDefault.windowTotal > 1.0 && cpuDefault.bottomTotal > 1.0,
             "Expected CPU piles in default retention run");

    auto runGpu = [&](const CpuOutcome &cpu, float retention, bool useShaderDefault,
                      double &outBottomTotal, double &outWindowTotal) -> bool {
        const int rows = 2;
        const int maxBins = std::max(cpu.bottomBins, cpu.windowBins);
        struct GpuSurfaceRawLocal {
            float rect[4];
            int meta[4];
        };
        std::vector<GpuSurfaceRawLocal> gsurfs(static_cast<size_t>(rows));
        gsurfs[0].rect[0] = cpu.bottomX;
        gsurfs[0].rect[1] = cpu.bottomY;
        gsurfs[0].rect[2] = cpu.bottomW;
        gsurfs[0].rect[3] = cpu.bottomPrevY;
        gsurfs[0].meta[0] = cpu.bottomBins;
        gsurfs[0].meta[1] = 1;
        gsurfs[0].meta[2] = 0;
        gsurfs[0].meta[3] = 0;
        gsurfs[1].rect[0] = cpu.windowX;
        gsurfs[1].rect[1] = cpu.windowY;
        gsurfs[1].rect[2] = cpu.windowW;
        gsurfs[1].rect[3] = cpu.windowPrevY;
        gsurfs[1].meta[0] = cpu.windowBins;
        gsurfs[1].meta[1] = 1;
        gsurfs[1].meta[2] = 0;
        gsurfs[1].meta[3] = 0;

        const size_t totalCells = static_cast<size_t>(rows) * static_cast<size_t>(maxBins);
        std::vector<GLuint> deposits(totalCells, 0u);
        std::vector<float> heights(totalCells * 2, 0.0f);
        std::vector<float> visibility(totalCells, 1.0f);
        std::vector<float> backupHeights(totalCells * 2, 0.0f);
        std::vector<GLuint> backupDeposits(totalCells, 0u);
        for (int b = 0; b < cpu.bottomBins; ++b) {
            heights[static_cast<size_t>(b) * 2 + 0] = cpu.initialBottom[static_cast<size_t>(b)];
        }
        for (int b = 0; b < cpu.windowBins; ++b) {
            heights[static_cast<size_t>(maxBins + b) * 2 + 0] = cpu.initialWindow[static_cast<size_t>(b)];
        }

        GLuint buffers[6] = {};
        pGenBuffers(6, buffers);
        pBindBuffer(kGlShaderStorageBuffer, buffers[0]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(gsurfs.size() * sizeof(GpuSurfaceRawLocal)),
                    gsurfs.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                    deposits.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                    heights.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                    visibility.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[4]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                    backupHeights.data(), kGlDynamicDraw);
        pBindBuffer(kGlShaderStorageBuffer, buffers[5]);
        pBufferData(kGlShaderStorageBuffer,
                    static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                    backupDeposits.data(), kGlDynamicDraw);
        for (GLuint i = 0; i < 6; ++i) {
            pBindBufferBase(kGlShaderStorageBuffer, 2 + i, buffers[i]);
        }

        GLuint heightTex = 0;
        pGenTextures(1, &heightTex);
        pBindTexture(kGlTexture2d, heightTex);
        pTexStorage2D(kGlTexture2d, 1, kGlRg32f, maxBins, rows);
        pBindImageTexture(0, heightTex, 0, 0, 0, kGlWriteOnly, kGlRg32f);

        pUseProgram(program);
        auto u = [&](const char *name) { return pGetUniformLocation(program, name); };
        pUniform1i(u("uSurfaceCount"), rows);
        pUniform1i(u("uMaxBins"), maxBins);
        pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
        pUniform1f(u("uWindStrength"), baseCfg.windStrength);
        pUniform1f(u("uMeltStep"), 0.0f);
        pUniform1f(u("uWindowMeltScale"), baseCfg.windowMeltScale);
        if (!useShaderDefault) {
            pUniform1f(u("uWindowGustRetention"), retention);
        }
        pUniform1f(u("uAccumLimit"), baseCfg.accumulationHeightLimit);
        pUniform1i(u("uCursorActive"), 0);
        pUniform1f(u("uPlowRadius"), 0.0f);
        pUniform1f(u("uCursorShoveForce"), 0.0f);
        pUniform1i(u("uCursorShoveEnabled"), 0);
        pUniform1ui(u("uAvalancheRowBits"), 0u);
        pUniform1i(u("uForceStore"), 0);
        pUniform1i(u("uExtraDepositCount"), 0);

        const GLuint groups = static_cast<GLuint>((maxBins + 127) / 128);
        for (const GustFrame &frame : cpu.frames) {
            pUniform1f(u("uDt"), kDt);
            pUniform1f(u("uTime"), frame.time);
            pUniform1f(u("uTimeWindBase"), frame.windBase);
            pUniform1f(u("uGustFactor"), frame.gust);
            pUniform1i(u("uPass"), 0);
            pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
            pMemoryBarrier(kGlShaderStorageBarrierBit);
            pUniform1i(u("uPass"), 1);
            pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
            pMemoryBarrier(kGlShaderStorageBarrierBit);
        }
        pFinish();
        pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
        pGetBufferSubData(kGlShaderStorageBuffer, 0,
                          static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                          heights.data());
        pBindBuffer(kGlShaderStorageBuffer, 0);
        const GLenum err = pGetError();
        pBindImageTexture(0, 0, 0, 0, 0, kGlReadOnly, kGlRg32f);
        pDeleteTextures(1, &heightTex);
        pDeleteBuffers(6, buffers);

        double bottomSum = 0.0;
        double windowSum = 0.0;
        for (int b = 0; b < cpu.bottomBins; ++b) {
            bottomSum += static_cast<double>(heights[static_cast<size_t>(b) * 2 + 0]);
        }
        for (int b = 0; b < cpu.windowBins; ++b) {
            windowSum += static_cast<double>(
                heights[static_cast<size_t>(maxBins + b) * 2 + 0]);
        }
        outBottomTotal = bottomSum;
        outWindowTotal = windowSum;
        return err == 0;
    };

    double gpuDefaultBottom = 0.0;
    double gpuDefaultWindow = 0.0;
    double gpuExplicitDefaultBottom = 0.0;
    double gpuExplicitDefaultWindow = 0.0;
    double gpuOneBottom = 0.0;
    double gpuOneWindow = 0.0;
    double gpuZeroBottom = 0.0;
    double gpuZeroWindow = 0.0;
    const bool okDefault = runGpu(cpuDefault, SnowConfig{}.windowGustRetention, true,
                                  gpuDefaultBottom, gpuDefaultWindow);
    const bool okExplicitDefault = runGpu(cpuDefault, SnowConfig{}.windowGustRetention, false,
                                          gpuExplicitDefaultBottom, gpuExplicitDefaultWindow);
    const bool okOne = runGpu(cpuDefault, 1.0f, false, gpuOneBottom, gpuOneWindow);
    const bool okZero = runGpu(cpuZero, 0.0f, false, gpuZeroBottom, gpuZeroWindow);
    pDeleteProgram(program);
    ctx.doneCurrent();

    QVERIFY2(okDefault && okExplicitDefault && okOne && okZero,
             "Compute accum dispatch produced a GL error");
    QVERIFY2(gpuDefaultWindow > 1.0 && gpuDefaultBottom > 1.0,
             "Expected GPU piles in default retention run");

    auto relDiff = [](double a, double b) {
        return std::abs(a - b) / std::max(1e-6, 0.5 * (a + b));
    };
    // Shader default must match the CPU default retention (no explicit uniform set).
    QVERIFY2(std::abs(gpuDefaultWindow - gpuExplicitDefaultWindow) <= 1e-3,
             qPrintable(QStringLiteral("Shader default retention differs from explicit 0.75: %1 vs %2")
                            .arg(gpuDefaultWindow, 0, 'f', 3)
                            .arg(gpuExplicitDefaultWindow, 0, 'f', 3)));
    QVERIFY2(relDiff(gpuDefaultWindow, cpuDefault.windowTotal) <= 0.12,
             qPrintable(QStringLiteral("Default retention window parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpuDefault.windowTotal, 0, 'f', 3)
                            .arg(gpuDefaultWindow, 0, 'f', 3)));
    QVERIFY2(relDiff(gpuDefaultBottom, cpuDefault.bottomTotal) <= 0.12,
             qPrintable(QStringLiteral("Default retention bottom parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpuDefault.bottomTotal, 0, 'f', 3)
                            .arg(gpuDefaultBottom, 0, 'f', 3)));
    QVERIFY2(relDiff(gpuZeroWindow, cpuZero.windowTotal) <= 0.12,
             qPrintable(QStringLiteral("Retention 0.0 window parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpuZero.windowTotal, 0, 'f', 3)
                            .arg(gpuZeroWindow, 0, 'f', 3)));
    QVERIFY2(relDiff(gpuZeroBottom, cpuZero.bottomTotal) <= 0.12,
             qPrintable(QStringLiteral("Retention 0.0 bottom parity mismatch: cpu=%1 gpu=%2")
                            .arg(cpuZero.bottomTotal, 0, 'f', 3)
                            .arg(gpuZeroBottom, 0, 'f', 3)));
    QVERIFY2(gpuOneWindow > gpuZeroWindow * 1.05,
             qPrintable(QStringLiteral("uWindowGustRetention had no effect: default=%1 zero=%2")
                            .arg(gpuOneWindow, 0, 'f', 3)
                            .arg(gpuZeroWindow, 0, 'f', 3)));
}

void TestLinuxSnow::testWindowSlideResizeMassConservation()
{
    SnowSimulation sim;
    sim.setSeed(1357u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 400;
    cfg.fallSpeed = 0.35f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.25f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("slide-resize-window");
    win.rect = QRectF(300.0, 240.0, 900.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    for (int f = 0; f < 45; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY(sim.surfaces().size() >= 2);
    QVERIFY(sim.surfaces()[1].hasSnow);

    auto surfaceMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const AccumSurface &surf : s.surfaces()) {
            for (float h : surf.heights) {
                sum += static_cast<double>(h);
            }
        }
        return sum;
    };
    auto clumpMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const SnowClump &c : s.clumps()) {
            sum += static_cast<double>(c.mass);
        }
        return sum;
    };
    const double surfaceBefore = surfaceMass(sim);
    const double clumpBefore = clumpMass(sim);
    const double bufferedBefore = static_cast<double>(sim.bufferedSlideMass());
    const double totalBefore = surfaceBefore + clumpBefore + bufferedBefore;
    const float spawnedBefore = sim.totalClumpMassSpawned();

    // Shrink the window width: resampleHeights drops mass and converts it into clumps.
    win.rect.setWidth(430.0);
    sim.setWindowsGlobal({win});
    const double surfaceAfter = surfaceMass(sim);
    const double clumpAfter = clumpMass(sim);
    const double bufferedAfter = static_cast<double>(sim.bufferedSlideMass());
    const double totalAfter = surfaceAfter + clumpAfter + bufferedAfter;
    const double clumpDelta = clumpAfter - clumpBefore;
    const float spawnedDelta = sim.totalClumpMassSpawned() - spawnedBefore;
    const double surfaceLoss = surfaceBefore - surfaceAfter;
    // Parked slide buffers may flush into clumps when the window is resized; that released
    // buffered mass is additional spawned mass beyond the direct surface resample loss.
    const double bufferedReleased = bufferedBefore - bufferedAfter;

    QVERIFY2(surfaceLoss > 0.1, "Expected resampling a narrower window to lose surface mass");
    QVERIFY2(clumpDelta > 0.1, "Expected lost resampled mass to become falling clumps");
    QVERIFY2(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps,
             "Active clump count exceeded the 64-clump cap");
    QVERIFY2(std::abs(totalAfter - totalBefore) <= std::max(1e-3, totalBefore * 1e-4),
             qPrintable(QStringLiteral("Mass not conserved across resize: before=%1 after=%2 "
                                       "surfaceLoss=%3 clumpDelta=%4")
                            .arg(totalBefore, 0, 'f', 4)
                            .arg(totalAfter, 0, 'f', 4)
                            .arg(surfaceLoss, 0, 'f', 4)
                            .arg(clumpDelta, 0, 'f', 4)));
    QVERIFY2(std::abs(spawnedDelta - (surfaceLoss + bufferedReleased)) <=
                 std::max(1e-2, surfaceLoss * 1e-3),
             qPrintable(QStringLiteral("Spawned clump mass %1 differs from resize surface loss %2 "
                                       "plus released buffered mass %3")
                            .arg(spawnedDelta, 0, 'f', 4)
                            .arg(surfaceLoss, 0, 'f', 4)
                            .arg(bufferedReleased, 0, 'f', 4)));
    qInfo().noquote() << QStringLiteral("resize mass conservation: totalBefore=%1 totalAfter=%2 "
                                         "surfaceLoss=%3 clumpDelta=%4 activeClumps=%5 "
                                         "releasedBuffered=%6")
                             .arg(totalBefore, 0, 'f', 4)
                             .arg(totalAfter, 0, 'f', 4)
                             .arg(surfaceLoss, 0, 'f', 4)
                             .arg(clumpDelta, 0, 'f', 4)
                             .arg(sim.clumps().size())
                             .arg(bufferedReleased, 0, 'f', 4);

    // Let the clumps fall and land on the bottom/taskbar; clump mass transfers into heights.
    for (int f = 0; f < 240; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
        QVERIFY(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps);
    }
    sim.clearAccumulation();
    QVERIFY(sim.clumps().empty());
}

void TestLinuxSnow::testWindowSlideClumpCountCap()
{
    SnowSimulation sim;
    sim.setSeed(2468u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 2400;
    cfg.fallSpeed = 1.0f;
    cfg.windStrength = 0.6f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = true;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.5f;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);

    QVector<WindowSurfaceInfo> wins;
    for (int i = 0; i < 10; ++i) {
        WindowSurfaceInfo w;
        w.id = QStringLiteral("cap-win-%1").arg(i);
        const float baseX = 80.0f + static_cast<float>(i % 5) * 340.0f;
        const float baseY = 120.0f + static_cast<float>(i / 5) * 360.0f;
        w.rect = QRectF(baseX, baseY, 240.0, 220.0);
        w.stackingOrder = i + 1;
        wins.push_back(w);
    }
    sim.setWindowsGlobal(wins);

    size_t peak = sim.clumps().size();
    auto checkCap = [&](const char *where) {
        peak = std::max(peak, sim.clumps().size());
        QVERIFY2(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps,
                 qPrintable(QStringLiteral("Clump cap exceeded at %1: %2 > %3")
                                .arg(QString::fromLatin1(where))
                                .arg(sim.clumps().size())
                                .arg(SnowSimulation::kMaxSnowClumps)));
    };
    checkCap("initial seed");

    GlobalSleighState sleigh;
    for (int f = 0; f < 120; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
        checkCap("simulation step");
    }

    for (int round = 0; round < 6; ++round) {
        for (WindowSurfaceInfo &w : wins) {
            const float baseW = (round & 1) ? 180.0f : 260.0f;
            w.rect.setWidth(baseW);
        }
        sim.setWindowsGlobal(wins);
        checkCap("resize");

        for (int shake = 0; shake < 4; ++shake) {
            for (int i = 0; i < wins.size(); ++i) {
                WindowSurfaceInfo &w = wins[i];
                const float baseX = 80.0f + static_cast<float>(i % 5) * 340.0f;
                const float baseY = 120.0f + static_cast<float>(i / 5) * 360.0f;
                const float dx = ((shake + i) % 2 == 0) ? 35.0f : -35.0f;
                w.rect = QRectF(baseX + dx, baseY, w.rect.width(), 220.0);
            }
            sim.setWindowsGlobal(wins);
            checkCap("shake");
        }
        for (int f = 72; f < 78; ++f) {
            sim.step(1.0f / 60.0f, sleigh);
            checkCap("post-shake step");
        }
    }
    QVERIFY2(peak > 0, "Stress scenario should spawn slide-off clumps");
    QVERIFY2(peak <= SnowSimulation::kMaxSnowClumps, "Peak active clumps exceeded 64");
    qInfo().noquote() << QStringLiteral("clump count cap stress: peak=%1 (limit=%2)")
                             .arg(peak)
                             .arg(SnowSimulation::kMaxSnowClumps);
}

void TestLinuxSnow::testWindowSlideDisabledProducesNoClumps()
{
    SnowSimulation sim;
    sim.setSeed(777u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 1200;
    cfg.fallSpeed = 1.0f;
    cfg.windStrength = 0.8f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = true;
    cfg.windowSlideEnabled = false;
    cfg.accumulationHeightLimit = 8.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("slide-disabled-window");
    win.rect = QRectF(300.0, 220.0, 620.0, 400.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});

    GlobalSleighState sleigh;
    for (int f = 0; f < 150; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
        QVERIFY2(sim.clumps().empty(), "windowSlideEnabled=false must never spawn clumps");
    }

    // Resize (resample loss path) must also stay clump-free.
    win.rect = QRectF(300.0, 220.0, 320.0, 400.0);
    sim.setWindowsGlobal({win});
    QVERIFY(sim.clumps().empty());
    win.rect = QRectF(300.0, 220.0, 640.0, 400.0);
    sim.setWindowsGlobal({win});
    QVERIFY(sim.clumps().empty());

    // Shake avalanche path must also stay clump-free.
    const float baseX = 300.0f;
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? baseX + 140.0f : baseX + 20.0f);
        sim.setWindowsGlobal({win});
        QVERIFY(sim.clumps().empty());
    }
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    qInfo().noquote() << QStringLiteral("windowSlideEnabled=false: activeClumps=%1 spawnedMass=%2")
                             .arg(sim.clumps().size())
                             .arg(sim.totalClumpMassSpawned(), 0, 'f', 3);
}

void TestLinuxSnow::testComputeWindowSlideParity()
{
    QSurfaceFormat fmt;
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    QOpenGLContext ctx;
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    const QSurfaceFormat actualFmt = ctx.format();
    if (actualFmt.majorVersion() < 4 ||
        (actualFmt.majorVersion() == 4 && actualFmt.minorVersion() < 3)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }
    QOffscreenSurface surface;
    surface.setFormat(actualFmt);
    surface.create();
    if (!surface.isValid() || !ctx.makeCurrent(&surface)) {
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    using GlCreateShaderFn = GLuint (*)(GLenum);
    using GlShaderSourceFn = void (*)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    using GlCompileShaderFn = void (*)(GLuint);
    using GlGetShaderivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetShaderInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteShaderFn = void (*)(GLuint);
    using GlCreateProgramFn = GLuint (*)();
    using GlAttachShaderFn = void (*)(GLuint, GLuint);
    using GlLinkProgramFn = void (*)(GLuint);
    using GlGetProgramivFn = void (*)(GLuint, GLenum, GLint *);
    using GlGetProgramInfoLogFn = void (*)(GLuint, GLsizei, GLsizei *, GLchar *);
    using GlDeleteProgramFn = void (*)(GLuint);
    using GlUseProgramFn = void (*)(GLuint);
    using GlGetUniformLocationFn = GLint (*)(GLuint, const GLchar *);
    using GlUniform1iFn = void (*)(GLint, GLint);
    using GlUniform1uiFn = void (*)(GLint, GLuint);
    using GlUniform1fFn = void (*)(GLint, GLfloat);
    using GlUniform2fFn = void (*)(GLint, GLfloat, GLfloat);
    using GlGenBuffersFn = void (*)(GLsizei, GLuint *);
    using GlBindBufferFn = void (*)(GLenum, GLuint);
    using GlBufferDataFn = void (*)(GLenum, GLsizeiptr, const void *, GLenum);
    using GlBindBufferBaseFn = void (*)(GLenum, GLuint, GLuint);
    using GlGetBufferSubDataFn = void (*)(GLenum, GLintptr, GLsizeiptr, void *);
    using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
    using GlDispatchComputeFn = void (*)(GLuint, GLuint, GLuint);
    using GlMemoryBarrierFn = void (*)(GLbitfield);
    using GlFinishFn = void (*)();
    using GlGetErrorFn = GLenum (*)();
    using GlGenTexturesFn = void (*)(GLsizei, GLuint *);
    using GlBindTextureFn = void (*)(GLenum, GLuint);
    using GlTexStorage2DFn = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    using GlBindImageTextureFn = void (*)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);
    using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);

    auto pCreateShader = glProc<GlCreateShaderFn>(&ctx, "glCreateShader");
    auto pShaderSource = glProc<GlShaderSourceFn>(&ctx, "glShaderSource");
    auto pCompileShader = glProc<GlCompileShaderFn>(&ctx, "glCompileShader");
    auto pGetShaderiv = glProc<GlGetShaderivFn>(&ctx, "glGetShaderiv");
    auto pGetShaderInfoLog = glProc<GlGetShaderInfoLogFn>(&ctx, "glGetShaderInfoLog");
    auto pDeleteShader = glProc<GlDeleteShaderFn>(&ctx, "glDeleteShader");
    auto pCreateProgram = glProc<GlCreateProgramFn>(&ctx, "glCreateProgram");
    auto pAttachShader = glProc<GlAttachShaderFn>(&ctx, "glAttachShader");
    auto pLinkProgram = glProc<GlLinkProgramFn>(&ctx, "glLinkProgram");
    auto pGetProgramiv = glProc<GlGetProgramivFn>(&ctx, "glGetProgramiv");
    auto pGetProgramInfoLog = glProc<GlGetProgramInfoLogFn>(&ctx, "glGetProgramInfoLog");
    auto pDeleteProgram = glProc<GlDeleteProgramFn>(&ctx, "glDeleteProgram");
    auto pUseProgram = glProc<GlUseProgramFn>(&ctx, "glUseProgram");
    auto pGetUniformLocation = glProc<GlGetUniformLocationFn>(&ctx, "glGetUniformLocation");
    auto pUniform1i = glProc<GlUniform1iFn>(&ctx, "glUniform1i");
    auto pUniform1ui = glProc<GlUniform1uiFn>(&ctx, "glUniform1ui");
    auto pUniform1f = glProc<GlUniform1fFn>(&ctx, "glUniform1f");
    auto pUniform2f = glProc<GlUniform2fFn>(&ctx, "glUniform2f");
    auto pGenBuffers = glProc<GlGenBuffersFn>(&ctx, "glGenBuffers");
    auto pBindBuffer = glProc<GlBindBufferFn>(&ctx, "glBindBuffer");
    auto pBufferData = glProc<GlBufferDataFn>(&ctx, "glBufferData");
    auto pBindBufferBase = glProc<GlBindBufferBaseFn>(&ctx, "glBindBufferBase");
    auto pGetBufferSubData = glProc<GlGetBufferSubDataFn>(&ctx, "glGetBufferSubData");
    auto pDeleteBuffers = glProc<GlDeleteBuffersFn>(&ctx, "glDeleteBuffers");
    auto pDispatchCompute = glProc<GlDispatchComputeFn>(&ctx, "glDispatchCompute");
    auto pMemoryBarrier = glProc<GlMemoryBarrierFn>(&ctx, "glMemoryBarrier");
    auto pFinish = glProc<GlFinishFn>(&ctx, "glFinish");
    auto pGetError = glProc<GlGetErrorFn>(&ctx, "glGetError");
    auto pGenTextures = glProc<GlGenTexturesFn>(&ctx, "glGenTextures");
    auto pBindTexture = glProc<GlBindTextureFn>(&ctx, "glBindTexture");
    auto pTexStorage2D = glProc<GlTexStorage2DFn>(&ctx, "glTexStorage2D");
    auto pBindImageTexture = glProc<GlBindImageTextureFn>(&ctx, "glBindImageTexture");
    auto pDeleteTextures = glProc<GlDeleteTexturesFn>(&ctx, "glDeleteTextures");

    if (!pCreateShader || !pShaderSource || !pCompileShader || !pGetShaderiv ||
        !pGetShaderInfoLog || !pDeleteShader || !pCreateProgram || !pAttachShader ||
        !pLinkProgram || !pGetProgramiv || !pGetProgramInfoLog || !pDeleteProgram ||
        !pUseProgram || !pGetUniformLocation || !pUniform1i || !pUniform1ui ||
        !pUniform1f || !pUniform2f || !pGenBuffers || !pBindBuffer || !pBufferData ||
        !pBindBufferBase || !pGetBufferSubData || !pDeleteBuffers || !pDispatchCompute ||
        !pMemoryBarrier || !pFinish || !pGetError || !pGenTextures || !pBindTexture ||
        !pTexStorage2D || !pBindImageTexture || !pDeleteTextures) {
        ctx.doneCurrent();
        REQUIRE_COMPUTE_OR_SKIP(requireComputeEnvSet());
    }

    constexpr GLenum kGlComputeShader = 0x91B9;
    constexpr GLenum kGlCompileStatus = 0x8B81;
    constexpr GLenum kGlLinkStatus = 0x8B82;
    constexpr GLenum kGlShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kGlShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kGlDynamicDraw = 0x88E8;
    constexpr GLenum kGlTexture2d = 0x0DE1;
    constexpr GLenum kGlRg32f = 0x8230;
    constexpr GLenum kGlReadOnly = 0x88B8;
    constexpr GLenum kGlWriteOnly = 0x88B9;

    const QFileInfo thisFile(QString::fromUtf8(__FILE__));
    const QString accumShaderPath = QDir(thisFile.absolutePath())
                                        .absoluteFilePath(QStringLiteral("../resources/shaders/snow_accum.comp"));
    QFile shaderFile(accumShaderPath);
    QVERIFY2(shaderFile.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("Failed to open %1").arg(accumShaderPath)));
    const QByteArray source = shaderFile.readAll();
    const char *sourcePtr = source.constData();
    const GLuint shader = pCreateShader(kGlComputeShader);
    pShaderSource(shader, 1, &sourcePtr, nullptr);
    pCompileShader(shader);
    GLint compileStatus = 0;
    pGetShaderiv(shader, kGlCompileStatus, &compileStatus);
    if (compileStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetShaderInfoLog(shader, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp compile failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }
    const GLuint program = pCreateProgram();
    pAttachShader(program, shader);
    pLinkProgram(program);
    pDeleteShader(shader);
    GLint linkStatus = 0;
    pGetProgramiv(program, kGlLinkStatus, &linkStatus);
    if (linkStatus == 0) {
        char log[4096] = {};
        GLsizei len = 0;
        pGetProgramInfoLog(program, sizeof(log), &len, log);
        QVERIFY2(false, qPrintable(QStringLiteral("snow_accum.comp link failed: %1")
                                       .arg(QString::fromLatin1(log, static_cast<int>(len)))));
    }

    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.accumulationHeightLimit = 6.0f;
    cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)

    WindowSurfaceInfo win;
    win.id = QStringLiteral("compute-slide-window");
    win.rect = QRectF(480.0, 260.0, 960.0, 520.0);
    win.stackingOrder = 1;

    constexpr float kDt = 1.0f / 30.0f;
    constexpr int kFrames = 30;
    struct SlideFrame {
        float time = 0.0f;
    };
    struct CpuOutcome {
        double spawnedMass = 0.0;
        double bufferedMass = 0.0;
        float bottomX = 0.0f;
        float bottomY = 0.0f;
        float bottomW = 0.0f;
        float bottomPrevY = 0.0f;
        float windowX = 0.0f;
        float windowY = 0.0f;
        float windowW = 0.0f;
        float windowPrevY = 0.0f;
        int bottomBins = 0;
        int windowBins = 0;
        std::vector<float> initialBottom;
        std::vector<float> initialWindow;
        std::vector<SlideFrame> frames;
    };

    SnowSimulation cpuSim;
    cpuSim.setSeed(4242u);
    cpuSim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    cpuSim.applyConfig(cfg);
    cpuSim.setWindowsGlobal({win});

    CpuOutcome cpu;
    if (cpuSim.surfaces().size() >= 2) {
        const AccumSurface &bottom = cpuSim.surfaces()[0];
        const AccumSurface &window = cpuSim.surfaces()[1];
        cpu.bottomX = bottom.localX;
        cpu.bottomY = bottom.localY;
        cpu.bottomW = bottom.width;
        cpu.bottomPrevY = bottom.prevLocalY;
        cpu.windowX = window.localX;
        cpu.windowY = window.localY;
        cpu.windowW = window.width;
        cpu.windowPrevY = window.prevLocalY;
        cpu.bottomBins = static_cast<int>(bottom.heights.size());
        cpu.windowBins = static_cast<int>(window.heights.size());
        cpu.initialBottom = bottom.heights;
        cpu.initialWindow = window.heights;
    }
    QVERIFY2(cpu.bottomBins >= 2 && cpu.windowBins >= 2, "Expected bottom and window surfaces");
    const float cpuSpawnedBefore = cpuSim.totalClumpMassSpawned();
    GlobalSleighState sleigh;
    cpu.frames.reserve(kFrames);
    for (int f = 0; f < kFrames; ++f) {
        cpuSim.step(kDt, sleigh);
        cpu.frames.push_back(SlideFrame{cpuSim.shaderTime()});
        QVERIFY(cpuSim.clumps().size() <= SnowSimulation::kMaxSnowClumps);
    }
    cpu.spawnedMass = static_cast<double>(cpuSim.totalClumpMassSpawned() - cpuSpawnedBefore);
    cpu.bufferedMass = static_cast<double>(cpuSim.bufferedSlideMass());
    QVERIFY2(cpu.spawnedMass + cpu.bufferedMass > 0.001,
             "CPU run should spawn or park slide-off clump mass");

    const int rows = 2;
    const int maxBins = std::max(cpu.bottomBins, cpu.windowBins);
    const size_t totalCells = static_cast<size_t>(rows) * static_cast<size_t>(maxBins);
    const size_t tailOffset = totalCells;
    const size_t depositWords = totalCells + SnowSimulation::kSlideEventTailWords;
    std::vector<GpuSurfaceRaw> gsurfs(static_cast<size_t>(rows));
    gsurfs[0].rect[0] = cpu.bottomX;
    gsurfs[0].rect[1] = cpu.bottomY;
    gsurfs[0].rect[2] = cpu.bottomW;
    gsurfs[0].rect[3] = cpu.bottomPrevY;
    gsurfs[0].meta[0] = cpu.bottomBins;
    gsurfs[0].meta[1] = 1;
    gsurfs[0].meta[2] = 0;
    gsurfs[0].meta[3] = 0;
    gsurfs[1].rect[0] = cpu.windowX;
    gsurfs[1].rect[1] = cpu.windowY;
    gsurfs[1].rect[2] = cpu.windowW;
    gsurfs[1].rect[3] = cpu.windowPrevY;
    gsurfs[1].meta[0] = cpu.windowBins;
    gsurfs[1].meta[1] = 1;
    gsurfs[1].meta[2] = 0;
    gsurfs[1].meta[3] = 0;

    std::vector<GLuint> deposits(depositWords, 0u);
    std::vector<float> heights(totalCells * 2, 0.0f);
    std::vector<float> visibility(totalCells, 1.0f);
    std::vector<float> backupHeights(totalCells * 2, 0.0f);
    std::vector<GLuint> backupDeposits(totalCells, 0u);
    for (int b = 0; b < cpu.bottomBins; ++b) {
        heights[static_cast<size_t>(b) * 2 + 0] = cpu.initialBottom[static_cast<size_t>(b)];
    }
    for (int b = 0; b < cpu.windowBins; ++b) {
        heights[static_cast<size_t>(maxBins + b) * 2 + 0] = cpu.initialWindow[static_cast<size_t>(b)];
    }

    GLuint buffers[6] = {};
    pGenBuffers(6, buffers);
    pBindBuffer(kGlShaderStorageBuffer, buffers[0]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(gsurfs.size() * sizeof(GpuSurfaceRaw)),
                gsurfs.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                deposits.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                heights.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[3]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                visibility.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[4]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                backupHeights.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[5]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                backupDeposits.data(), kGlDynamicDraw);
    for (GLuint i = 0; i < 6; ++i) {
        pBindBufferBase(kGlShaderStorageBuffer, 2 + i, buffers[i]);
    }

    GLuint heightTex = 0;
    pGenTextures(1, &heightTex);
    pBindTexture(kGlTexture2d, heightTex);
    pTexStorage2D(kGlTexture2d, 1, kGlRg32f, maxBins, rows);
    pBindImageTexture(0, heightTex, 0, 0, 0, kGlWriteOnly, kGlRg32f);

    pUseProgram(program);
    auto u = [&](const char *name) { return pGetUniformLocation(program, name); };
    pUniform1i(u("uSurfaceCount"), rows);
    pUniform1i(u("uMaxBins"), maxBins);
    pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
    pUniform1f(u("uWindStrength"), cfg.windStrength);
    pUniform1f(u("uMeltStep"), 0.0f);
    pUniform1f(u("uWindowMeltScale"), cfg.windowMeltScale);
    pUniform1f(u("uGustFactor"), 0.0f);
    pUniform1f(u("uAccumLimit"), cfg.accumulationHeightLimit);
    pUniform1i(u("uCursorActive"), 0);
    pUniform1f(u("uPlowRadius"), 0.0f);
    pUniform1f(u("uCursorShoveForce"), 0.0f);
    pUniform1i(u("uCursorShoveEnabled"), 0);
    pUniform1ui(u("uAvalancheRowBits"), 0u);
    pUniform1i(u("uForceStore"), 0);
    pUniform1i(u("uExtraDepositCount"), 0);
    pUniform1i(u("uWindowSlideEnabled"), 1);
    pUniform1i(u("uSlideEventOffset"), static_cast<GLint>(tailOffset));
    pUniform1i(u("uExtraRowDepositCount"), 0);

    const GLuint groups = static_cast<GLuint>((maxBins + 127) / 128);
    for (const SlideFrame &frame : cpu.frames) {
        pUniform1f(u("uDt"), kDt);
        pUniform1f(u("uTime"), frame.time);
        pUniform1f(u("uTimeWindBase"), 0.0f);
        pUniform1i(u("uPass"), 0);
        pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
        pMemoryBarrier(kGlShaderStorageBarrierBit);
        pUniform1i(u("uPass"), 1);
        pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
        pMemoryBarrier(kGlShaderStorageBarrierBit);
    }
    pFinish();
    std::vector<GLuint> tail(SnowSimulation::kSlideEventTailWords, 0u);
    pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
    pGetBufferSubData(kGlShaderStorageBuffer,
                      static_cast<GLintptr>(tailOffset * sizeof(GLuint)),
                      static_cast<GLsizeiptr>(tail.size() * sizeof(GLuint)),
                      tail.data());
    pBindBuffer(kGlShaderStorageBuffer, 0);
    const GLenum err = pGetError();

    // Second check: force window bins above uAccumLimit and verify the pass emits slide events
    // for the clamp excess instead of silently swallowing overfull window snow.
    const float overExcess = 0.5f;
    const float overHeight = cfg.accumulationHeightLimit + overExcess;
    std::vector<float> overHeights(totalCells * 2, 0.0f);
    for (int b = 0; b < cpu.windowBins; ++b) {
        overHeights[static_cast<size_t>(maxBins + b) * 2 + 0] = overHeight;
    }
    std::vector<GLuint> freshDeposits(depositWords, 0u);
    pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(freshDeposits.size() * sizeof(GLuint)),
                freshDeposits.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, buffers[2]);
    pBufferData(kGlShaderStorageBuffer,
                static_cast<GLsizeiptr>(overHeights.size() * sizeof(float)),
                overHeights.data(), kGlDynamicDraw);
    pBindBuffer(kGlShaderStorageBuffer, 0);
    pUniform1f(u("uDt"), 0.0f);
    pUniform1f(u("uTime"), 0.0f);
    pUniform1i(u("uPass"), 0);
    pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
    pMemoryBarrier(kGlShaderStorageBarrierBit);
    pUniform1i(u("uPass"), 1);
    pDispatchCompute(groups, static_cast<GLuint>(rows), 1);
    pMemoryBarrier(kGlShaderStorageBarrierBit);
    pFinish();
    std::vector<GLuint> overTail(SnowSimulation::kSlideEventTailWords, 0u);
    pBindBuffer(kGlShaderStorageBuffer, buffers[1]);
    pGetBufferSubData(kGlShaderStorageBuffer,
                      static_cast<GLintptr>(tailOffset * sizeof(GLuint)),
                      static_cast<GLsizeiptr>(overTail.size() * sizeof(GLuint)),
                      overTail.data());
    pBindBuffer(kGlShaderStorageBuffer, 0);
    const GLenum errOver = pGetError();

    pBindImageTexture(0, 0, 0, 0, 0, kGlReadOnly, kGlRg32f);
    pDeleteTextures(1, &heightTex);
    pDeleteBuffers(6, buffers);
    pDeleteProgram(program);
    ctx.doneCurrent();

    QVERIFY2(err == 0, qPrintable(QStringLiteral("Compute slide accum dispatch GL error: %1").arg(err)));
    QVERIFY2(errOver == 0, qPrintable(QStringLiteral("Compute over-limit slide GL error: %1").arg(errOver)));
    const int overCount = static_cast<int>(
        std::min<uint32_t>(overTail[0], static_cast<uint32_t>(SnowSimulation::kMaxSnowClumps)));
    double overEventMass = 0.0;
    for (int i = 0; i < overCount; ++i) {
        const size_t base = 1 + static_cast<size_t>(i) * 3;
        overEventMass += static_cast<double>(overTail[base + 2]) * 0.001;
    }
    overEventMass += static_cast<double>(overTail[1 + SnowSimulation::kMaxSnowClumps * 3]) * 0.001;
    const double expectedOverMass = static_cast<double>(cpu.windowBins) * overExcess;
    QVERIFY2(std::abs(overEventMass - expectedOverMass) <= 1e-3,
             qPrintable(QStringLiteral("Over-limit window bin clump mass mismatch: expected=%1 gpu=%2")
                            .arg(expectedOverMass, 0, 'f', 4)
                            .arg(overEventMass, 0, 'f', 4)));
    const uint32_t rawCount = std::min<uint32_t>(tail[0],
                                                static_cast<uint32_t>(SnowSimulation::kMaxSnowClumps));
    QVERIFY2(rawCount > 0, "Compute accum pass emitted no slide-off clump events");
    double gpuEventMass = 0.0;
    for (uint32_t i = 0; i < rawCount; ++i) {
        const size_t base = 1 + static_cast<size_t>(i) * 3;
        gpuEventMass += static_cast<double>(tail[base + 2]) * 0.001;
    }
    gpuEventMass += static_cast<double>(tail[1 + SnowSimulation::kMaxSnowClumps * 3]) * 0.001;
    QVERIFY2(gpuEventMass > 0.001, "Compute slide events carried no mass");

    const double cpuSlideMass = cpu.spawnedMass + cpu.bufferedMass;
    const double relDiff = std::abs(gpuEventMass - cpuSlideMass) /
                           std::max(1e-6, 0.5 * (gpuEventMass + cpuSlideMass));
    QVERIFY2(relDiff <= 0.25,
             qPrintable(QStringLiteral("Compute slide-off clump mass parity mismatch: cpu=%1 gpu=%2 "
                                       "relDiff=%3%%")
                            .arg(cpuSlideMass, 0, 'f', 4)
                            .arg(gpuEventMass, 0, 'f', 4)
                            .arg(relDiff * 100.0, 0, 'f', 2)));
    qInfo().noquote() << QStringLiteral("compute slide parity: cpuSpawnedMass=%1 cpuParkedMass=%2 "
                                         "gpuEventMass=%3 relDiffPct=%4 events=%5 overLimitMass=%6/%7")
                             .arg(cpu.spawnedMass, 0, 'f', 4)
                             .arg(cpu.bufferedMass, 0, 'f', 4)
                             .arg(gpuEventMass, 0, 'f', 4)
                             .arg(relDiff * 100.0, 0, 'f', 2)
                             .arg(rawCount)
                             .arg(overEventMass, 0, 'f', 4)
                             .arg(expectedOverMass, 0, 'f', 4);
}

void TestLinuxSnow::testWindowSlideBufferedOverflowThreshold()
{
    SnowSimulation sim;
    sim.setSeed(3141u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 50;
    cfg.fallSpeed = 0.1f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.windowShakeAvalanche = false;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("buffer-threshold-window");
    win.rect = QRectF(300.0, 240.0, 900.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    QCOMPARE(sim.surfaces()[1].kind, SurfaceKind::Window);

    const AccumSurface &window = sim.surfaces()[1];
    const int bins = static_cast<int>(window.heights.size());
    QVERIFY(bins >= 80);
    const float limit = cfg.accumulationHeightLimit;
    const float threshold = SnowSimulation::kBaseSlideSpawnThreshold * cfg.windowSlideScale;
    const int overBin = bins / 2;
    std::vector<float> seeded(static_cast<size_t>(bins), 0.0f);
    for (int b = 12; b < bins - 12; ++b) {
        seeded[static_cast<size_t>(b)] = limit;
    }

    // Seven sub-threshold injections park 7 * 0.4 = 2.8 < 3.0;
    // the eighth injection crosses the spawn threshold.
    const float excessPerStep = 0.4f;
    const int injections = 8;
    GlobalSleighState sleigh;
    double injected = 0.0;
    for (int i = 0; i < injections; ++i) {
        seeded[static_cast<size_t>(overBin)] = limit + excessPerStep;
        sim.syncGpuHeights(1, seeded.data(), bins);
        sim.step(1.0f / 30.0f, sleigh);
        injected += static_cast<double>(excessPerStep);
        const double parked = static_cast<double>(sim.bufferedSlideMass());
        if (i + 1 < injections) {
            QVERIFY2(sim.clumps().empty(),
                     "Sub-threshold overflow must stay parked in slide buffers");
            QVERIFY2(std::abs(parked - injected) <= 1e-4,
                     qPrintable(QStringLiteral("Parked overflow %1 differs from injected %2")
                                    .arg(parked, 0, 'f', 5)
                                    .arg(injected, 0, 'f', 5)));
            QVERIFY2(parked < static_cast<double>(threshold),
                     "Parked overflow crossed the spawn threshold early");
        }
    }

    QCOMPARE(sim.clumps().size(), size_t(1));
    const SnowClump &clump = sim.clumps().front();
    QVERIFY2(std::abs(static_cast<double>(clump.mass) - injected) <= 1e-4,
             qPrintable(QStringLiteral("Single threshold clump mass %1 differs from accumulated %2")
                            .arg(clump.mass, 0, 'f', 5)
                            .arg(injected, 0, 'f', 5)));
    QVERIFY2(std::abs(static_cast<double>(sim.bufferedSlideMass())) <= 1e-4,
             "Bucket should reset after spawning the threshold clump");
    QVERIFY2(std::abs(static_cast<double>(sim.totalClumpMassSpawned()) - injected) <= 1e-4,
             "Spawned clump mass accounting should equal the accumulated overflow");
    QVERIFY2(std::abs(static_cast<double>(sim.surfaces()[1].heights[overBin]) -
                      static_cast<double>(limit)) <= 1e-3,
             "Over-limit excess must be clamped out of the window row after conversion");
    qInfo().noquote() << QStringLiteral("single overflow threshold: injected=%1 clumpMass=%2 "
                                         "parked=%3 threshold=%4")
                             .arg(injected, 0, 'f', 4)
                             .arg(clump.mass, 0, 'f', 4)
                             .arg(sim.bufferedSlideMass(), 0, 'f', 5)
                             .arg(threshold, 0, 'f', 2);
}

void TestLinuxSnow::testWindowSlideEdgeAlignedAndMovedSpawn()
{
    auto makeConfig = [](bool shakeAvalanche) {
        SnowConfig cfg;
        cfg.flakeDensity = 50;
        cfg.fallSpeed = 0.1f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowSlideEnabled = true;
        cfg.windowSlideScale = 1.0f;
        cfg.windowShakeAvalanche = shakeAvalanche;
        cfg.accumulationHeightLimit = 12.0f;
        cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
        return cfg;
    };

    // Part A: near-simultaneous overflow at both far edges must spawn edge-aligned clumps,
    // never a single clump averaged to the window centre.
    {
        SnowSimulation sim;
        sim.setSeed(2718u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        const SnowConfig cfg = makeConfig(false);
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("edge-spawn-window");
        win.rect = QRectF(300.0, 240.0, 900.0, 420.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        QVERIFY(sim.surfaces().size() >= 2);
        const AccumSurface &window = sim.surfaces()[1];
        QVERIFY2(window.width >= 600.0f, "Edge alignment test needs a wide window");

        const int bins = static_cast<int>(window.heights.size());
        const float limit = cfg.accumulationHeightLimit;
        const int leftBin = 25;
        const int rightBin = bins - 26;
        QVERIFY(leftBin > 12 && rightBin < bins - 12);
        std::vector<float> seeded(static_cast<size_t>(bins), 0.0f);
        for (int b = 12; b < bins - 12; ++b) {
            seeded[static_cast<size_t>(b)] = limit;
        }
        const float excess = 0.4f;
        GlobalSleighState sleigh;
        for (int i = 0; i < 8; ++i) {
            seeded[static_cast<size_t>(leftBin)] = limit + excess;
            seeded[static_cast<size_t>(rightBin)] = limit + excess;
            sim.syncGpuHeights(1, seeded.data(), bins);
            sim.step(1.0f / 30.0f, sleigh);
            if (i < 7) {
                QVERIFY2(sim.clumps().empty(),
                         "Sub-threshold edge overflow must not spawn mid-window clumps");
            }
        }
        QCOMPARE(sim.clumps().size(), size_t(2));

        const float leftEdge = window.localX;
        const float rightEdge = window.localX + window.width;
        const float center = window.localX + window.width * 0.5f;
        const float edgeBand = window.width * 0.25f;
        int leftCount = 0;
        int rightCount = 0;
        for (const SnowClump &c : sim.clumps()) {
            const float dLeft = std::abs(c.x - leftEdge);
            const float dRight = std::abs(c.x - rightEdge);
            QVERIFY2(std::min(dLeft, dRight) <= edgeBand,
                     qPrintable(QStringLiteral("Clump x=%1 is not near either window edge "
                                               "(localX=%2 width=%3)")
                                    .arg(c.x, 0, 'f', 2)
                                    .arg(window.localX, 0, 'f', 2)
                                    .arg(window.width, 0, 'f', 2)));
            QVERIFY2(std::abs(c.x - center) > edgeBand,
                     "Edge overflow clump must not drift to the window centre");
            if (dLeft < dRight) {
                ++leftCount;
            } else {
                ++rightCount;
            }
        }
        QVERIFY2(leftCount == 1 && rightCount == 1,
                 "Each far-edge bucket must spawn its own edge-aligned clump");
        qInfo().noquote() << QStringLiteral("edge-aligned spawn: clumps=%1 leftX=%2 rightX=%3 "
                                             "windowLeft=%4 windowRight=%5 center=%6")
                                 .arg(sim.clumps().size())
                                 .arg(sim.clumps()[0].x, 0, 'f', 2)
                                 .arg(sim.clumps()[1].x, 0, 'f', 2)
                                 .arg(leftEdge, 0, 'f', 2)
                                 .arg(rightEdge, 0, 'f', 2)
                                 .arg(center, 0, 'f', 2);
    }

    // Part B: parked bucket moments are stored in local-X, so moving the window before
    // flushing the bucket spawns at the moved position, not the old world position.
    {
        SnowSimulation sim;
        sim.setSeed(1618u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        const SnowConfig cfg = makeConfig(true);
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("moved-buffer-window");
        win.rect = QRectF(300.0, 260.0, 800.0, 400.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        QVERIFY(sim.surfaces().size() >= 2);
        const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
        const int parkedBin = 100;

        GpuSlideEvent ev;
        ev.surfaceIdx = 1;
        ev.bin = parkedBin;
        ev.mass = 2.0f; // below the 3.0 spawn threshold
        sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
        QVERIFY(sim.clumps().empty());
        QVERIFY2(std::abs(static_cast<double>(sim.bufferedSlideMass()) - 2.0) <= 1e-4,
                 "Sub-threshold overflow should remain parked in its local bucket");

        // Keep the row non-empty (so the shake avalanche still triggers) while removing
        // enough height that the row itself cannot spawn clumps.
        std::vector<float> tiny(static_cast<size_t>(bins), 0.0f);
        tiny[static_cast<size_t>(bins / 2)] = 0.019f;
        sim.syncGpuHeights(1, tiny.data(), bins);
        QVERIFY(sim.clumps().empty());

        win.rect.moveLeft(700.0);
        sim.setWindowsGlobal({win});
        QVERIFY(sim.clumps().empty());
        const float movedLocalX = sim.surfaces()[1].localX;
        QVERIFY(std::abs(movedLocalX - 700.0f) <= 1e-3f);
        QVERIFY2(std::abs(static_cast<double>(sim.bufferedSlideMass()) - 2.0) <= 1e-4,
                 "Horizontal move must preserve parked bucket mass");

        for (int i = 0; i < 8 && sim.clumps().empty(); ++i) {
            win.rect.moveLeft((i % 2 == 0) ? 900.0f : 700.0f);
            sim.setWindowsGlobal({win});
        }
        QVERIFY2(sim.clumps().size() == 1, "Rapid reversal should flush parked overflow");

        const SnowClump &clump = sim.clumps().front();
        const float currentLocalX = sim.surfaces()[1].localX;
        const float expectedLocalOffset =
            (static_cast<float>(parkedBin) + 0.5f) * static_cast<float>(SnowSimulation::kBinWidthPx);
        const float expectedWorldX = currentLocalX + expectedLocalOffset;
        const float oldWorldX = 300.0f + expectedLocalOffset;
        QVERIFY2(currentLocalX > 600.0f, "Window should have moved horizontally before flush");
        QVERIFY2(std::abs(clump.x - expectedWorldX) <= 0.5f,
                 qPrintable(QStringLiteral("Flushed clump x=%1 should be aligned to moved window "
                                           "localX=%2 + offset=%3")
                                    .arg(clump.x, 0, 'f', 3)
                                    .arg(currentLocalX, 0, 'f', 3)
                                    .arg(expectedLocalOffset, 0, 'f', 3)));
        QVERIFY2(std::abs(clump.x - oldWorldX) > 100.0f,
                 "Flushed clump must not use the old pre-move world position");
        QVERIFY2(std::abs(static_cast<double>(clump.mass) - 2.0) <= 1e-3,
                 "Flushed clump should carry the parked bucket mass");
        QVERIFY2(static_cast<double>(sim.bufferedSlideMass()) <= 1e-4,
                 "Bucket should be empty after flushing");
        qInfo().noquote() << QStringLiteral("moved-window flush: clumpX=%1 movedLocalX=%2 "
                                             "expectedX=%3 oldWorldX=%4 mass=%5")
                                 .arg(clump.x, 0, 'f', 3)
                                 .arg(currentLocalX, 0, 'f', 3)
                                 .arg(expectedWorldX, 0, 'f', 3)
                                 .arg(oldWorldX, 0, 'f', 3)
                                 .arg(clump.mass, 0, 'f', 4);
    }
}

void TestLinuxSnow::testWindowSlideClumpCapAllCapBounded()
{
    SnowSimulation sim;
    sim.setSeed(4242u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));

    SnowConfig cfg;
    cfg.flakeDensity = 2400;
    cfg.fallSpeed = 1.0f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = true;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("all-cap-window");
    win.rect = QRectF(300.0, 180.0, 900.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    sim.clearAccumulation();
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

    const float scale = cfg.windowSlideScale;
    const float maxClumpMass = SnowSimulation::kBaseMaxClumpMass * scale;
    const float threshold = SnowSimulation::kBaseSlideSpawnThreshold * scale;
    const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
    const int centerBin = bins / 2;
    auto injectSingle = [&](int bin, float mass) {
        GpuSlideEvent ev;
        ev.surfaceIdx = 1;
        ev.bin = bin;
        ev.mass = mass;
        sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
    };
    auto checkPoolBounds = [&](const char *where) {
        QVERIFY2(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps,
                 qPrintable(QStringLiteral("Clump cap exceeded at %1: %2 > %3")
                                .arg(QString::fromLatin1(where))
                                .arg(sim.clumps().size())
                                .arg(SnowSimulation::kMaxSnowClumps)));
        for (const SnowClump &c : sim.clumps()) {
            QVERIFY2(c.mass <= maxClumpMass + 1e-4f,
                     qPrintable(QStringLiteral("Clump mass %1 exceeded cap %2 at %3")
                                    .arg(c.mass, 0, 'f', 4)
                                    .arg(maxClumpMass, 0, 'f', 4)
                                    .arg(QString::fromLatin1(where))));
        }
    };

    // Fill the bounded pool with 64 distinct threshold-sized clumps.
    for (size_t i = 0; i < SnowSimulation::kMaxSnowClumps; ++i) {
        injectSingle(centerBin, threshold);
        checkPoolBounds("pool fill");
    }
    QCOMPARE(sim.clumps().size(), SnowSimulation::kMaxSnowClumps);
    QVERIFY2(std::abs(static_cast<double>(sim.totalClumpMassSpawned()) -
                      static_cast<double>(SnowSimulation::kMaxSnowClumps) *
                          static_cast<double>(threshold)) <= 1e-3,
             "Pool-fill spawned mass accounting mismatch");

    // One large injection must merge into under-cap clumps up to the per-clump cap and
    // relieve the remaining all-cap overflow as powder (never by re-buffering it).
    injectSingle(centerBin, maxClumpMass * static_cast<float>(SnowSimulation::kMaxSnowClumps) + 50.0f);
    checkPoolBounds("all-cap saturation");
    QCOMPARE(sim.clumps().size(), SnowSimulation::kMaxSnowClumps);
    for (const SnowClump &c : sim.clumps()) {
        QVERIFY2(std::abs(c.mass - maxClumpMass) <= 1e-3f,
                 qPrintable(QStringLiteral("All-cap saturation should fill every clump to %1, "
                                           "got %2")
                                    .arg(maxClumpMass, 0, 'f', 4)
                                    .arg(c.mass, 0, 'f', 4)));
    }

    // Repeated all-cap overflow frames must keep the pool bounded and must not grow the
    // parked slide buffers without bound.
    const int bucketCount = 8;
    std::vector<int> binsUsed;
    for (int i = 1; i <= bucketCount; ++i) {
        binsUsed.push_back((i * bins) / (bucketCount + 1));
    }
    double maxBuffered = 0.0;
    const double bufferLimit =
        static_cast<double>(SnowSimulation::kMaxSnowClumps) * static_cast<double>(threshold);
    for (int frame = 0; frame < 120; ++frame) {
        for (int b : binsUsed) {
            injectSingle(b, threshold * 0.4f);
            checkPoolBounds("all-cap overflow");
            const double buffered = static_cast<double>(sim.bufferedSlideMass());
            QVERIFY2(buffered < bufferLimit,
                     qPrintable(QStringLiteral("Buffered slide mass %1 exceeded bound %2 at frame %3")
                                    .arg(buffered, 0, 'f', 3)
                                    .arg(bufferLimit, 0, 'f', 3)
                                    .arg(frame)));
        }
        injectSingle(binsUsed[static_cast<size_t>(frame) % binsUsed.size()],
                     threshold * 1.25f);
        checkPoolBounds("all-cap trigger");
        maxBuffered = std::max(maxBuffered, static_cast<double>(sim.bufferedSlideMass()));
        QVERIFY2(static_cast<double>(sim.bufferedSlideMass()) < bufferLimit,
                 "Repeated all-cap overflow grew the slide buffers past the bound");
    }
    QCOMPARE(sim.clumps().size(), SnowSimulation::kMaxSnowClumps);
    QVERIFY2(maxBuffered < bufferLimit * 0.5,
             qPrintable(QStringLiteral("All-cap buffered peak %1 was unexpectedly large (bound %2)")
                            .arg(maxBuffered, 0, 'f', 3)
                            .arg(bufferLimit, 0, 'f', 3)));
    qInfo().noquote() << QStringLiteral("all-cap bounded overflow: clumps=%1 peakMass=%2 maxBuffered=%3 "
                                         "bufferBound=%4 threshold=%5")
                             .arg(sim.clumps().size())
                             .arg(sim.clumps().empty() ? 0.0f : sim.clumps().front().mass, 0, 'f', 4)
                             .arg(maxBuffered, 0, 'f', 3)
                             .arg(bufferLimit, 0, 'f', 3)
                             .arg(threshold, 0, 'f', 2);
}

void TestLinuxSnow::testClumpLandingKernelWideSpread()
{
    auto rowMass = [](const AccumSurface &surf) {
        double sum = 0.0;
        for (float h : surf.heights) {
            sum += static_cast<double>(h);
        }
        return sum;
    };
    struct LandingOutcome {
        bool valid = false;
        int nonzeroBins = 0;
        double deposited = 0.0;
        double spawnedMass = 0.0;
        double otherSurfaceMass = 0.0;
    };
    auto runLanding = [&](float targetMass) {
        LandingOutcome out;
        SnowSimulation sim;
        sim.setSeed(5150u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.flakeDensity = 50;
        cfg.fallSpeed = 0.4f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowSlideEnabled = true;
        cfg.windowSlideScale = 1.0f;
        cfg.windowShakeAvalanche = false;
        cfg.accumulationHeightLimit = 24.0f;
        sim.applyConfig(cfg);

        WindowSurfaceInfo win;
        win.id = QStringLiteral("kernel-spawn-window");
        win.rect = QRectF(300.0, 120.0, 900.0, 300.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        if (sim.surfaces().size() < 2) {
            return out;
        }
        sim.clearAccumulation();
        if (!sim.clumps().empty()) {
            return out;
        }

        const int spawnBin = static_cast<int>(sim.surfaces()[1].heights.size()) / 2;
        auto inject = [&](float mass) {
            GpuSlideEvent ev;
            ev.surfaceIdx = 1;
            ev.bin = spawnBin;
            ev.mass = mass;
            sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
        };
        const float pre = std::min(2.5f, targetMass * 0.5f);
        inject(pre);
        if (!sim.clumps().empty()) {
            return out;
        }
        inject(targetMass - pre);
        if (sim.clumps().size() != 1) {
            return out;
        }
        out.spawnedMass = static_cast<double>(sim.clumps().front().mass);

        GlobalSleighState sleigh;
        for (int f = 0; f < 400 && !sim.clumps().empty(); ++f) {
            sim.stepGpuAux(1.0f / 60.0f, sleigh);
        }
        if (!sim.clumps().empty()) {
            return out;
        }
        const AccumSurface &bottom = sim.surfaces()[0];
        for (float h : bottom.heights) {
            if (h > 1e-6f) {
                ++out.nonzeroBins;
            }
            out.deposited += static_cast<double>(h);
        }
        for (size_t s = 1; s < sim.surfaces().size(); ++s) {
            out.otherSurfaceMass += rowMass(sim.surfaces()[s]);
        }
        out.otherSurfaceMass += static_cast<double>(sim.bufferedSlideMass());
        out.valid = true;
        return out;
    };

    const LandingOutcome heavy = runLanding(10.0f);
    const LandingOutcome light = runLanding(3.0f);
    QVERIFY2(heavy.valid, "Heavy clump should spawn and land on the empty bottom");
    QVERIFY2(light.valid, "Light clump should spawn and land on the empty bottom");
    QVERIFY2(heavy.nonzeroBins > 5,
             qPrintable(QStringLiteral("Heavy clump landing kernel spanned only %1 bins")
                            .arg(heavy.nonzeroBins)));
    QVERIFY2(std::abs(heavy.deposited - heavy.spawnedMass) <= 1e-3,
             qPrintable(QStringLiteral("Heavy clump deposited %1 vs clump mass %2")
                            .arg(heavy.deposited, 0, 'f', 4)
                            .arg(heavy.spawnedMass, 0, 'f', 4)));
    QVERIFY2(std::abs(heavy.deposited - 10.0) <= 1e-3,
             "Heavy clump mass should be conservation-equal to the injected 10.0");
    QVERIFY2(heavy.nonzeroBins > light.nonzeroBins,
             qPrintable(QStringLiteral("Heavier clump kernel (%1 bins) should span more bins "
                                       "than light clump kernel (%2 bins)")
                            .arg(heavy.nonzeroBins)
                            .arg(light.nonzeroBins)));
    QVERIFY2(std::abs(light.deposited - light.spawnedMass) <= 1e-3,
             "Light clump deposit should equal its clump mass");
    QVERIFY2(heavy.otherSurfaceMass <= 1e-4,
             "Empty bottom landing should leave source window surfaces untouched");
    qInfo().noquote() << QStringLiteral("landing kernel spread: heavyBins=%1 heavyDeposited=%2/%3 "
                                         "lightBins=%4 lightDeposited=%5/%6")
                             .arg(heavy.nonzeroBins)
                             .arg(heavy.deposited, 0, 'f', 4)
                             .arg(heavy.spawnedMass, 0, 'f', 4)
                             .arg(light.nonzeroBins)
                             .arg(light.deposited, 0, 'f', 4)
                             .arg(light.spawnedMass, 0, 'f', 4);
}

void TestLinuxSnow::testClumpPassThroughSaturatedWindow()
{
    auto surfaceMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const AccumSurface &surf : s.surfaces()) {
            for (float h : surf.heights) {
                sum += static_cast<double>(h);
            }
        }
        return sum;
    };
    auto clumpMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const SnowClump &c : s.clumps()) {
            sum += static_cast<double>(c.mass);
        }
        return sum;
    };
    auto rowMass = [](const AccumSurface &surf) {
        double sum = 0.0;
        for (float h : surf.heights) {
            sum += static_cast<double>(h);
        }
        return sum;
    };

    constexpr int kSpawnerIdx = 1;
    constexpr int kUpperIdx = 2;
    constexpr int kLowerIdx = 3;

    struct PassOutcome {
        bool valid = false;
        bool landedOnUpper = false;
        bool survivedOnUpper = false;
        bool clumpsEmptyFinal = false;
        int sourceAfterLanding = -1;
        float preMass = 0.0f;
        float postMass = 0.0f;
        float preSize = 0.0f;
        float postSize = 0.0f;
        double clumpMassAfterLanding = 0.0;
        double upperMassBefore = 0.0;
        double upperMassDelta = 0.0;
        double lowerMassFinal = 0.0;
        double totalBefore = 0.0;
        double totalAfterLanding = 0.0;
        double totalFinal = 0.0;
    };

    auto runPassThrough = [&](float upperHeadroom) {
        PassOutcome out;
        SnowSimulation sim;
        sim.setSeed(8181u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.flakeDensity = 50;
        cfg.fallSpeed = 0.2f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowSlideEnabled = true;
        cfg.windowSlideScale = 1.0f;
        cfg.windowShakeAvalanche = false;
        cfg.accumulationHeightLimit = 12.0f;
        cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
        sim.applyConfig(cfg);

        WindowSurfaceInfo spawner;
        spawner.id = QStringLiteral("pass-spawner");
        spawner.rect = QRectF(820.0, 80.0, 160.0, 100.0);
        spawner.stackingOrder = 1;
        WindowSurfaceInfo upper;
        upper.id = QStringLiteral("pass-upper");
        upper.rect = QRectF(500.0, 400.0, 800.0, 240.0);
        upper.stackingOrder = 2;
        WindowSurfaceInfo lower;
        lower.id = QStringLiteral("pass-lower");
        lower.rect = QRectF(500.0, 760.0, 800.0, 180.0);
        lower.stackingOrder = 3;
        sim.setWindowsGlobal({spawner, upper, lower});
        if (sim.surfaces().size() != 4 ||
            sim.surfaces()[kUpperIdx].kind != SurfaceKind::Window ||
            sim.surfaces()[kLowerIdx].kind != SurfaceKind::Window) {
            return out;
        }
        sim.clearAccumulation();

        const int upperBins = static_cast<int>(sim.surfaces()[kUpperIdx].heights.size());
        std::vector<float> upperHeights(static_cast<size_t>(upperBins),
                                        cfg.accumulationHeightLimit - upperHeadroom);
        sim.syncGpuHeights(kUpperIdx, upperHeights.data(), upperBins);
        out.upperMassBefore = rowMass(sim.surfaces()[kUpperIdx]);

        const int spawnBin = static_cast<int>(sim.surfaces()[kSpawnerIdx].heights.size()) / 2;
        auto inject = [&](float mass) {
            GpuSlideEvent ev;
            ev.surfaceIdx = kSpawnerIdx;
            ev.bin = spawnBin;
            ev.mass = mass;
            sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
        };
        inject(1.5f);
        if (!sim.clumps().empty()) {
            return out;
        }
        inject(4.5f);
        if (sim.clumps().size() != 1) {
            return out;
        }
        const double upperBefore = out.upperMassBefore;
        const double lowerBefore = rowMass(sim.surfaces()[kLowerIdx]);
        out.totalBefore = surfaceMass(sim) + clumpMass(sim) +
                          static_cast<double>(sim.bufferedSlideMass());
        GlobalSleighState sleigh;
        for (int f = 0; f < 300; ++f) {
            if (sim.clumps().size() != 1) {
                break;
            }
            const SnowClump before = sim.clumps().front();
            sim.stepGpuAux(1.0f / 60.0f, sleigh);
            if (!sim.clumps().empty() && before.sourceSurface == kSpawnerIdx &&
                sim.clumps().front().sourceSurface == kUpperIdx) {
                const SnowClump after = sim.clumps().front();
                out.landedOnUpper = true;
                out.sourceAfterLanding = after.sourceSurface;
                out.preMass = before.mass;
                out.postMass = after.mass;
                out.preSize = before.size;
                out.postSize = after.size;
                out.clumpMassAfterLanding = static_cast<double>(after.mass);
                out.upperMassDelta = rowMass(sim.surfaces()[kUpperIdx]) - upperBefore;
                out.totalAfterLanding = surfaceMass(sim) + clumpMass(sim) +
                                        static_cast<double>(sim.bufferedSlideMass());
                break;
            }
        }
        if (!out.landedOnUpper) {
            return out;
        }
        out.survivedOnUpper = sim.clumps().size() == 1 &&
                              sim.clumps().front().sourceSurface == kUpperIdx &&
                              sim.clumps().front().mass > 0.01f;
        if (!out.survivedOnUpper) {
            return out;
        }
        for (int f = 0; f < 400 && !sim.clumps().empty(); ++f) {
            sim.stepGpuAux(1.0f / 60.0f, sleigh);
        }
        out.clumpsEmptyFinal = sim.clumps().empty();
        out.lowerMassFinal = rowMass(sim.surfaces()[kLowerIdx]) - lowerBefore;
        out.totalFinal = surfaceMass(sim) + clumpMass(sim) +
                         static_cast<double>(sim.bufferedSlideMass());
        out.valid = true;
        return out;
    };

    const PassOutcome fullSaturation = runPassThrough(0.0f);
    const PassOutcome partialSaturation = runPassThrough(0.1f);

    QVERIFY2(fullSaturation.valid && fullSaturation.landedOnUpper,
             "Fully saturated upper window should be hit and pass the clump through");
    QCOMPARE(fullSaturation.sourceAfterLanding, kUpperIdx);
    QVERIFY(fullSaturation.survivedOnUpper);
    QVERIFY2(std::abs(fullSaturation.postMass - 6.0f) <= 1e-3f,
             "Fully saturated upper row should pass the entire clump mass through");
    QVERIFY2(std::abs(fullSaturation.postMass - fullSaturation.preMass) <= 1e-3f,
             "Saturated pass-through remainder should equal the pre-impact clump mass");
    QVERIFY2(std::abs(fullSaturation.upperMassDelta) <= 1e-3,
             "Fully saturated upper row should absorb zero mass");
    QVERIFY2(std::abs(fullSaturation.postSize - fullSaturation.preSize) <= 1e-3f,
             "Zero absorption keeps the recomputed clump size unchanged");
    QVERIFY2(std::abs(fullSaturation.totalAfterLanding - fullSaturation.totalBefore) <= 1e-3,
             qPrintable(QStringLiteral("Mass not conserved during full-saturation landing: "
                                       "%1 vs %2")
                            .arg(fullSaturation.totalAfterLanding, 0, 'f', 5)
                            .arg(fullSaturation.totalBefore, 0, 'f', 5)));
    QVERIFY(fullSaturation.clumpsEmptyFinal);
    QVERIFY2(std::abs(fullSaturation.lowerMassFinal - fullSaturation.clumpMassAfterLanding) <= 1e-3,
             qPrintable(QStringLiteral("Lower window received %1 vs surviving remainder %2")
                            .arg(fullSaturation.lowerMassFinal, 0, 'f', 5)
                            .arg(fullSaturation.clumpMassAfterLanding, 0, 'f', 5)));
    QVERIFY2(std::abs(fullSaturation.totalFinal - fullSaturation.totalBefore) <= 1e-3,
             "Total mass not conserved after full-saturation cascade");

    QVERIFY2(partialSaturation.valid && partialSaturation.landedOnUpper,
             "Partially saturated upper window should be hit and pass a remainder through");
    QCOMPARE(partialSaturation.sourceAfterLanding, kUpperIdx);
    QVERIFY(partialSaturation.survivedOnUpper);
    QVERIFY2(partialSaturation.postMass < partialSaturation.preMass - 0.5f,
             "Partial saturation should absorb part of the landing mass");
    QVERIFY2(std::abs(static_cast<double>(partialSaturation.postMass) -
                      (static_cast<double>(partialSaturation.preMass) -
                       partialSaturation.upperMassDelta)) <= 1e-3,
             "Surviving clump mass must equal the deposit remainder");
    QVERIFY2(partialSaturation.postSize < partialSaturation.preSize - 1e-3f,
             "Reduced remainder mass must shrink the recomputed clump size");
    QVERIFY2(std::abs(partialSaturation.totalAfterLanding - partialSaturation.totalBefore) <= 1e-3,
             qPrintable(QStringLiteral("Mass not conserved during partial saturation landing: "
                                       "%1 vs %2")
                            .arg(partialSaturation.totalAfterLanding, 0, 'f', 5)
                            .arg(partialSaturation.totalBefore, 0, 'f', 5)));
    QVERIFY(partialSaturation.clumpsEmptyFinal);
    QVERIFY2(std::abs(partialSaturation.lowerMassFinal -
                      partialSaturation.clumpMassAfterLanding) <= 1e-3,
             qPrintable(QStringLiteral("Lower window received %1 vs surviving remainder %2")
                            .arg(partialSaturation.lowerMassFinal, 0, 'f', 5)
                            .arg(partialSaturation.clumpMassAfterLanding, 0, 'f', 5)));
    QVERIFY2(std::abs(partialSaturation.totalFinal - partialSaturation.totalBefore) <= 1e-3,
             "Total mass not conserved after partial-saturation cascade");
    qInfo().noquote() << QStringLiteral("window pass-through: full(pre=%1 post=%2 size %3->%4 "
                                         "absorbed=%5 lower=%6) partial(pre=%7 post=%8 "
                                         "size %9->%10 absorbed=%11 lower=%12)")
                             .arg(fullSaturation.preMass, 0, 'f', 4)
                             .arg(fullSaturation.postMass, 0, 'f', 4)
                             .arg(fullSaturation.preSize, 0, 'f', 4)
                             .arg(fullSaturation.postSize, 0, 'f', 4)
                             .arg(fullSaturation.upperMassDelta, 0, 'f', 4)
                             .arg(fullSaturation.lowerMassFinal, 0, 'f', 4)
                             .arg(partialSaturation.preMass, 0, 'f', 4)
                             .arg(partialSaturation.postMass, 0, 'f', 4)
                             .arg(partialSaturation.preSize, 0, 'f', 4)
                             .arg(partialSaturation.postSize, 0, 'f', 4)
                             .arg(partialSaturation.upperMassDelta, 0, 'f', 4)
                             .arg(partialSaturation.lowerMassFinal, 0, 'f', 4);
}

void TestLinuxSnow::testClumpEdgeOverhangConservation()
{
    SnowSimulation sim;
    sim.setSeed(7373u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 50;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.windowShakeAvalanche = false;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
    sim.applyConfig(cfg);

    constexpr int kSpawnerIdx = 1;
    constexpr int kUpperIdx = 2;
    constexpr int kLowerIdx = 3;
    WindowSurfaceInfo spawner;
    spawner.id = QStringLiteral("overhang-spawner");
    spawner.rect = QRectF(495.0, 120.0, 200.0, 100.0);
    spawner.stackingOrder = 1;
    WindowSurfaceInfo upper;
    upper.id = QStringLiteral("overhang-upper");
    upper.rect = QRectF(600.0, 420.0, 900.0, 220.0);
    upper.stackingOrder = 2;
    WindowSurfaceInfo lower;
    lower.id = QStringLiteral("overhang-lower");
    lower.rect = QRectF(100.0, 780.0, 1700.0, 180.0);
    lower.stackingOrder = 3;
    sim.setWindowsGlobal({spawner, upper, lower});
    QVERIFY(sim.surfaces().size() == 4);
    sim.clearAccumulation();
    QVERIFY(sim.clumps().empty());

    auto surfaceMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const AccumSurface &surf : s.surfaces()) {
            for (float h : surf.heights) {
                sum += static_cast<double>(h);
            }
        }
        return sum;
    };
    auto clumpMass = [](const SnowSimulation &s) {
        double sum = 0.0;
        for (const SnowClump &c : s.clumps()) {
            sum += static_cast<double>(c.mass);
        }
        return sum;
    };
    auto rowMass = [](const AccumSurface &surf) {
        double sum = 0.0;
        for (float h : surf.heights) {
            sum += static_cast<double>(h);
        }
        return sum;
    };
    auto inject = [&](float mass) {
        GpuSlideEvent ev;
        ev.surfaceIdx = kSpawnerIdx;
        ev.bin = static_cast<int>(sim.surfaces()[kSpawnerIdx].heights.size()) / 2;
        ev.mass = mass;
        sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
    };

    inject(2.0f);
    QVERIFY(sim.clumps().empty());
    inject(8.0f);
    QCOMPARE(sim.clumps().size(), size_t(1));
    QVERIFY2(std::abs(sim.clumps().front().mass - 10.0f) <= 1e-3f,
             "Heavy edge clump should carry ~10 mass");
    const double totalInitial = surfaceMass(sim) + clumpMass(sim) +
                                static_cast<double>(sim.bufferedSlideMass());

    GlobalSleighState sleigh;
    SnowClump before;
    bool landed = false;
    for (int f = 0; f < 300; ++f) {
        if (sim.clumps().size() != 1) {
            break;
        }
        before = sim.clumps().front();
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
        if (sim.clumps().empty()) {
            break;
        }
        const SnowClump &after = sim.clumps().front();
        if (before.sourceSurface == kSpawnerIdx && after.sourceSurface == kUpperIdx) {
            landed = true;
            break;
        }
    }
    QVERIFY2(landed, "Heavy clump should land on the upper window near its left edge");
    QCOMPARE(sim.clumps().size(), size_t(1));
    const SnowClump after = sim.clumps().front();

    const AccumSurface &upperSurf = sim.surfaces()[kUpperIdx];
    const AccumSurface &lowerSurf = sim.surfaces()[kLowerIdx];
    const int upperBins = static_cast<int>(upperSurf.heights.size());
    const int centerBin = std::clamp(
        static_cast<int>((after.x - upperSurf.localX) /
                         static_cast<float>(SnowSimulation::kBinWidthPx)),
        0, upperBins - 1);
    QVERIFY2(centerBin <= 3,
             qPrintable(QStringLiteral("Expected an edge-adjacent landing near bin 0, got bin %1")
                            .arg(centerBin)));

    const float landingMass = before.mass;
    const int radius = std::clamp(
        static_cast<int>(std::ceil(2.0f + std::sqrt(landingMass) * 1.2f)), 2, 10);
    constexpr double kPiD = 3.14159265358979323846;
    const double denom = static_cast<double>(radius + 1);
    double fullWeightSum = 0.0;
    double inBoundsWeightSum = 0.0;
    double bin0RawWeight = 0.0;
    for (int d = -radius; d <= radius; ++d) {
        const double w = 0.5 * (1.0 + std::cos(kPiD * static_cast<double>(d) / denom));
        fullWeightSum += w;
        const int nb = centerBin + d;
        if (nb >= 0 && nb < upperBins) {
            inBoundsWeightSum += w;
            if (nb == 0) {
                bin0RawWeight = w;
            }
        }
    }
    QVERIFY2(inBoundsWeightSum > 0.0 && fullWeightSum > inBoundsWeightSum + 1e-3,
             "Edge landing must split kernel weight between in-bounds and overhang shares");

    const double expectedInBounds =
        static_cast<double>(landingMass) * inBoundsWeightSum / fullWeightSum;
    const double expectedOverhang = static_cast<double>(landingMass) - expectedInBounds;
    const double expectedBin0 =
        static_cast<double>(landingMass) * bin0RawWeight / fullWeightSum;
    const double renormalizedBin0 =
        static_cast<double>(landingMass) * bin0RawWeight / inBoundsWeightSum;
    QVERIFY2(expectedOverhang > 0.8, "Expected a substantial out-of-bounds overhang share");

    const double upperMass = rowMass(upperSurf);
    const double lowerMass = rowMass(lowerSurf);
    QVERIFY2(after.sourceSurface == kUpperIdx,
             "Overhang remainder should survive as a clump sourced from the upper window");
    QVERIFY2(after.mass > 0.01f, "Overhang remainder clump must stay alive");
    QVERIFY2(std::abs(static_cast<double>(after.mass) - expectedOverhang) <= 1e-3,
             qPrintable(QStringLiteral("Surviving overhang clump mass %1 differs from expected %2")
                            .arg(after.mass, 0, 'f', 4)
                            .arg(expectedOverhang, 0, 'f', 4)));
    QVERIFY2(std::abs(upperMass - expectedInBounds) <= 1e-3,
             qPrintable(QStringLiteral("Upper deposit %1 differs from in-bounds share %2")
                            .arg(upperMass, 0, 'f', 4)
                            .arg(expectedInBounds, 0, 'f', 4)));
    QVERIFY2(std::abs(static_cast<double>(upperSurf.heights[0]) - expectedBin0) <= 1e-3,
             qPrintable(QStringLiteral("Bin 0 height %1 differs from un-renormalized share %2")
                            .arg(upperSurf.heights[0], 0, 'f', 4)
                            .arg(expectedBin0, 0, 'f', 4)));
    QVERIFY2(static_cast<double>(upperSurf.heights[0]) < renormalizedBin0 - 0.05,
             qPrintable(QStringLiteral("Bin 0 height %1 looks crammed to the renormalized share %2")
                            .arg(upperSurf.heights[0], 0, 'f', 4)
                            .arg(renormalizedBin0, 0, 'f', 4)));
    QVERIFY2(std::abs(lowerMass) <= 1e-4, "Lower surface should still be empty after upper landing");
    const double totalAfterLanding =
        upperMass + lowerMass + static_cast<double>(after.mass) + rowMass(sim.surfaces()[kSpawnerIdx]) +
        rowMass(sim.surfaces()[0]) + static_cast<double>(sim.bufferedSlideMass());
    QVERIFY2(std::abs(totalAfterLanding - totalInitial) <= 1e-3,
             qPrintable(QStringLiteral("Total mass not conserved at edge landing: %1 vs %2")
                            .arg(totalAfterLanding, 0, 'f', 4)
                            .arg(totalInitial, 0, 'f', 4)));

    for (int f = 0; f < 400 && !sim.clumps().empty(); ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
    }
    QVERIFY2(sim.clumps().empty(), "Overhang remainder should deposit on lower window and end");
    const double upperFinal = rowMass(sim.surfaces()[kUpperIdx]);
    const double lowerFinal = rowMass(sim.surfaces()[kLowerIdx]);
    QVERIFY2(std::abs(upperFinal - expectedInBounds) <= 1e-3,
             "Upper surface mass should remain unchanged after the remainder falls through");
    QVERIFY2(std::abs(lowerFinal - expectedOverhang) <= 1e-3,
             qPrintable(QStringLiteral("Lower surface should receive overhang %1, got %2")
                            .arg(expectedOverhang, 0, 'f', 4)
                            .arg(lowerFinal, 0, 'f', 4)));
    const double totalFinal = surfaceMass(sim) + clumpMass(sim) +
                              static_cast<double>(sim.bufferedSlideMass());
    QVERIFY2(std::abs(totalFinal - totalInitial) <= 1e-3,
             qPrintable(QStringLiteral("Total mass not conserved after cascade: %1 vs %2")
                            .arg(totalFinal, 0, 'f', 4)
                            .arg(totalInitial, 0, 'f', 4)));
    qInfo().noquote() << QStringLiteral("edge overhang: landingBin=%1 upper=%2 overhangClump=%3 "
                                         "lowerFinal=%4 bin0=%5 renormCap=%6 totalErr=%7")
                             .arg(centerBin)
                             .arg(upperMass, 0, 'f', 4)
                             .arg(after.mass, 0, 'f', 4)
                             .arg(lowerFinal, 0, 'f', 4)
                             .arg(upperSurf.heights[0], 0, 'f', 4)
                             .arg(renormalizedBin0, 0, 'f', 4)
                             .arg(std::abs(totalFinal - totalInitial), 0, 'f', 6);
}

void TestLinuxSnow::testClumpTerminatesOnSaturatedBottom()
{
    SnowSimulation sim;
    sim.setSeed(6060u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 50;
    cfg.fallSpeed = 0.4f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.windowShakeAvalanche = false;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("bottom-term-spawner");
    win.rect = QRectF(700.0, 120.0, 500.0, 200.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    sim.clearAccumulation();

    auto rowMass = [](const AccumSurface &surf) {
        double sum = 0.0;
        for (float h : surf.heights) {
            sum += static_cast<double>(h);
        }
        return sum;
    };
    const int bottomBins = static_cast<int>(sim.surfaces()[0].heights.size());
    std::vector<float> saturatedBottom(static_cast<size_t>(bottomBins),
                                       cfg.accumulationHeightLimit);
    sim.syncGpuHeights(0, saturatedBottom.data(), bottomBins);
    const double bottomMassBefore = rowMass(sim.surfaces()[0]);
    QVERIFY2(std::abs(bottomMassBefore - static_cast<double>(bottomBins) *
                                             static_cast<double>(cfg.accumulationHeightLimit)) <= 1e-3,
             "Bottom row should be fully saturated before the drop");

    const int spawnBin = static_cast<int>(sim.surfaces()[1].heights.size()) / 2;
    auto inject = [&](float mass) {
        GpuSlideEvent ev;
        ev.surfaceIdx = 1;
        ev.bin = spawnBin;
        ev.mass = mass;
        sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{ev}, 0.0f);
    };
    inject(1.5f);
    inject(4.5f);
    QCOMPARE(sim.clumps().size(), size_t(1));
    const float clumpMass = sim.clumps().front().mass;
    QVERIFY2(std::abs(clumpMass - 6.0f) <= 1e-3f,
             "Expected a single 6.0 mass clump above the saturated bottom");

    GlobalSleighState sleigh;
    int framesToErase = -1;
    for (int f = 1; f <= 360; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
        if (sim.clumps().empty()) {
            framesToErase = f;
            break;
        }
        QCOMPARE(sim.clumps().size(), size_t(1));
    }
    QVERIFY2(framesToErase > 0 && framesToErase <= 360,
             "Clump must be erased on landing on the saturated bottom within bounded frames");
    const double bottomMassAfter = rowMass(sim.surfaces()[0]);
    QVERIFY2(std::abs(bottomMassAfter - bottomMassBefore) <= 1e-3,
             "Saturated bottom must not absorb additional height from the dropped clump");
    for (int f = 0; f < 30; ++f) {
        sim.stepGpuAux(1.0f / 60.0f, sleigh);
        QVERIFY2(sim.clumps().empty(), "Erased clump must not bounce or reappear");
    }
    qInfo().noquote() << QStringLiteral("saturated bottom termination: clumpMass=%1 "
                                         "erasedAfterFrames=%2 bottomDelta=%3")
                             .arg(clumpMass, 0, 'f', 3)
                             .arg(framesToErase)
                             .arg(bottomMassAfter - bottomMassBefore, 0, 'f', 6);
}

void TestLinuxSnow::testWindowSlideDisabledBuffersStayEmpty()
{
    SnowSimulation sim;
    sim.setSeed(9090u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    cfg.fallSpeed = 0.4f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = true;
    cfg.windowSlideEnabled = false;
    cfg.windowSlideScale = 1.25f;
    cfg.accumulationHeightLimit = 8.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("disabled-overflow-window");
    win.rect = QRectF(300.0, 220.0, 620.0, 400.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

    const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
    std::vector<float> over(static_cast<size_t>(bins), cfg.accumulationHeightLimit + 4.0f);
    sim.syncGpuHeights(1, over.data(), bins);
    GlobalSleighState sleigh;
    for (int f = 0; f < 30; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
        QVERIFY2(sim.clumps().empty(), "windowSlideEnabled=false must not spawn clumps");
        QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    }

    std::vector<GpuSlideEvent> events;
    for (int i = 0; i < 16; ++i) {
        GpuSlideEvent ev;
        ev.surfaceIdx = 1;
        ev.bin = (i * bins) / 16;
        ev.mass = 5.321f;
        events.push_back(ev);
    }
    sim.applyGpuSlideEvents(events, 50.0f);
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

    win.rect = QRectF(300.0, 220.0, 320.0, 400.0);
    sim.setWindowsGlobal({win});
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    for (int i = 0; i < 6; ++i) {
        win.rect.moveLeft((i % 2 == 0) ? 440.0f : 300.0f);
        sim.setWindowsGlobal({win});
        QVERIFY(sim.clumps().empty());
        QCOMPARE(sim.bufferedSlideMass(), 0.0f);
        QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    }
    sim.step(1.0f / 60.0f, sleigh);
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    qInfo().noquote() << QStringLiteral("disabled overflow gating: clumps=%1 bufferedMass=%2 "
                                         "spawnedMass=%3")
                             .arg(sim.clumps().size())
                             .arg(sim.bufferedSlideMass(), 0, 'f', 3)
                             .arg(sim.totalClumpMassSpawned(), 0, 'f', 3);
}

void TestLinuxSnow::testWeatherModifierComposition()
{
    const auto near = [](float a, float b, float eps = 1e-5f) {
        return std::abs(a - b) <= eps;
    };

    // Neutral inputs must produce exactly 1.0 everywhere.
    WeatherModifiers neutral;
    WeatherModifiers out = composeModifiers(neutral, neutral, neutral);
    QCOMPARE(out.densityScale, 1.0f);
    QCOMPARE(out.fallSpeedScale, 1.0f);
    QCOMPARE(out.windScale, 1.0f);
    QCOMPARE(out.gustScale, 1.0f);
    QCOMPARE(out.accumScale, 1.0f);
    QCOMPARE(out.decorationDetailScale, 1.0f);

    // Dynamic + Real blend: multiply per channel, clamped to safe bounds.
    WeatherModifiers dyn;
    dyn.densityScale = 1.8f;
    dyn.fallSpeedScale = 1.25f;
    dyn.windScale = 2.2f;
    dyn.gustScale = 2.8f;
    WeatherModifiers real;
    real.densityScale = 1.5f;
    real.windScale = 1.3f;
    real.accumScale = 1.7f;
    out = composeModifiers(dyn, real, neutral);
    QVERIFY(near(out.densityScale, 2.7f));
    QVERIFY(near(out.fallSpeedScale, 1.25f));
    QVERIFY(near(out.windScale, 2.2f * 1.3f));
    QVERIFY(near(out.gustScale, 2.8f));
    QVERIFY(near(out.accumScale, 1.7f));
    QCOMPARE(out.decorationDetailScale, 1.0f);

    // Adaptive Quality applies last as a hard upper cap (including on weather boosts > 1.0),
    // while adaptive 1.0 means full quality / no cap.
    WeatherModifiers adaptive;
    adaptive.densityScale = 0.6f;
    adaptive.decorationDetailScale = 0.5f;
    out = composeModifiers(dyn, real, adaptive);
    QCOMPARE(out.densityScale, 0.6f);
    QCOMPARE(out.decorationDetailScale, 0.5f);
    QVERIFY(near(out.windScale, 2.2f * 1.3f));
    QVERIFY(near(out.gustScale, 2.8f));

    WeatherModifiers lowDyn;
    lowDyn.densityScale = 0.6f;
    WeatherModifiers lowerAdaptive;
    lowerAdaptive.densityScale = 0.8f;
    QVERIFY(near(composeModifiers(lowDyn, neutral, lowerAdaptive).densityScale, 0.6f,
                 1e-6f));
    WeatherModifiers windCap;
    windCap.windScale = 0.7f;
    QCOMPARE(composeModifiers(dyn, real, windCap).windScale, 0.7f);

    // Upper safe bounds: extreme dynamic + real products are clamped, not unbounded.
    WeatherModifiers huge;
    huge.densityScale = 100.0f;
    huge.fallSpeedScale = 100.0f;
    huge.windScale = 100.0f;
    huge.gustScale = 100.0f;
    huge.accumScale = 100.0f;
    huge.decorationDetailScale = 100.0f;
    out = composeModifiers(huge, huge, neutral);
    QCOMPARE(out.densityScale, weather_modifier_bounds::kMaxDensityScale);
    QCOMPARE(out.fallSpeedScale, weather_modifier_bounds::kMaxFallSpeedScale);
    QCOMPARE(out.windScale, weather_modifier_bounds::kMaxWindScale);
    QCOMPARE(out.gustScale, weather_modifier_bounds::kMaxGustScale);
    QCOMPARE(out.accumScale, weather_modifier_bounds::kMaxAccumScale);
    QCOMPARE(out.decorationDetailScale, weather_modifier_bounds::kMaxDecorationDetailScale);

    // Lower safe bounds.
    WeatherModifiers tiny;
    tiny.densityScale = 0.0f;
    tiny.fallSpeedScale = 0.0f;
    tiny.windScale = 0.0f;
    tiny.gustScale = 0.0f;
    tiny.accumScale = 0.0f;
    tiny.decorationDetailScale = 0.0f;
    out = composeModifiers(tiny, neutral, neutral);
    QCOMPARE(out.densityScale, weather_modifier_bounds::kMinDensityScale);
    QCOMPARE(out.fallSpeedScale, weather_modifier_bounds::kMinFallSpeedScale);
    QCOMPARE(out.windScale, weather_modifier_bounds::kMinWindScale);
    QCOMPARE(out.gustScale, weather_modifier_bounds::kMinGustScale);
    QCOMPARE(out.accumScale, weather_modifier_bounds::kMinAccumScale);
    QCOMPARE(out.decorationDetailScale, weather_modifier_bounds::kMinDecorationDetailScale);

    // Non-finite inputs fall back to neutral rather than producing NaN/Inf.
    WeatherModifiers nanMod;
    nanMod.densityScale = std::numeric_limits<float>::quiet_NaN();
    nanMod.windScale = std::numeric_limits<float>::infinity();
    WeatherModifiers realOne;
    realOne.densityScale = 1.5f;
    out = composeModifiers(nanMod, realOne, neutral);
    QVERIFY(std::isfinite(out.densityScale));
    QVERIFY(std::isfinite(out.windScale));
    QVERIFY(near(out.densityScale, 1.5f));
    QVERIFY(near(out.windScale, 1.0f));
}

void TestLinuxSnow::testActiveParticleCursorNoPoolRebuild()
{
    SnowSimulation sim;
    sim.setSeed(4242u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    cfg.reindeerEnabled = false;
    sim.applyConfig(cfg);
    (void)sim.consumeParticlePoolDirty(); // drain initial pool allocation

    const auto activeExportCount = [](const SnowSimulation &s) {
        return std::clamp(s.activeParticleCount(), 0, s.particlePoolSize());
    };
    const int poolSize = sim.particlePoolSize();
    QCOMPARE(poolSize, 1200); // 400 base * max 3.0 weather density scale
    QCOMPARE(sim.activeParticleCount(), 400);
    QCOMPARE(sim.effectiveFlakeCount(), 400);
    QCOMPARE(static_cast<int>(sim.instances().size()), 400);
    QCOMPARE(activeExportCount(sim), 400);
    QCOMPARE(static_cast<int>(sim.exportGpuParticlePool().size()), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());

    // Density ramp down (e.g. calm weather or adaptive step): cursor moves, pool untouched.
    WeatherModifiers mods;
    mods.densityScale = 0.5f;
    sim.setWeatherModifiers(mods);
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY2(!sim.consumeParticlePoolDirty(), "Density ramp must not mark the particle pool dirty");
    QCOMPARE(sim.activeParticleCount(), 200);
    QCOMPARE(sim.effectiveFlakeCount(), 200);
    QCOMPARE(static_cast<int>(sim.instances().size()), 200);
    QCOMPARE(activeExportCount(sim), 200);

    // Density ramp up beyond the original active count, plus fall/wind/gust/accum modifiers.
    mods.densityScale = 1.8f;
    mods.fallSpeedScale = 1.25f;
    mods.windScale = 2.2f;
    mods.gustScale = 2.8f;
    mods.accumScale = 1.5f;
    sim.setWeatherModifiers(mods);
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());
    QCOMPARE(sim.activeParticleCount(), 720);
    QCOMPARE(sim.effectiveFlakeCount(), 720);
    QCOMPARE(static_cast<int>(sim.instances().size()), 720);
    QCOMPARE(activeExportCount(sim), 720);
    QVERIFY(std::abs(sim.effectiveFallSpeed() - cfg.fallSpeed * 1.25f) < 1e-5f);
    QVERIFY(std::abs(sim.effectiveWindStrength() - cfg.windStrength * 2.2f) < 1e-5f);
    QVERIFY(std::abs(sim.weatherModifiers().gustScale - 2.8f) < 1e-5f);
    QVERIFY(std::abs(sim.weatherModifiers().accumScale - 1.5f) < 1e-5f);

    GlobalSleighState sleigh;
    for (int f = 0; f < 12; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());
    QCOMPARE(sim.activeParticleCount(), 720);
    QVERIFY(sim.instances().size() >= 720);

    // Legacy power-profile density path also only moves the cursor now.
    sim.setDensityScale(0.5f);
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());
    QCOMPARE(sim.activeParticleCount(), 360); // 400 * 0.5 * 1.8
    QCOMPARE(static_cast<int>(sim.instances().size()), 360);
    sim.setDensityScale(1.0f);
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());
    QCOMPARE(sim.activeParticleCount(), 720);

    // Back to neutral restores the base cursor with no pool rebuild/dirty flag.
    sim.setWeatherModifiers(WeatherModifiers{});
    QCOMPARE(sim.particlePoolSize(), poolSize);
    QVERIFY(!sim.consumeParticlePoolDirty());
    QCOMPARE(sim.activeParticleCount(), 400);
    QCOMPARE(sim.effectiveFlakeCount(), 400);
    QCOMPARE(static_cast<int>(sim.instances().size()), 400);
    QCOMPARE(activeExportCount(sim), 400);
}

void TestLinuxSnow::testSnowballBallisticIntegration()
{
    constexpr float kDt = 1.0f / 60.0f;
    Snowball b;
    b.x = 100.0f;
    b.y = 200.0f;
    b.vx = 150.0f;
    b.vy = -500.0f;
    b.spin = 2.0f;
    for (int i = 0; i < 10; ++i) {
        SnowballPhysics::integrate(b, kDt, 0.0f);
    }
    const float t = kDt * 10.0f;
    QVERIFY(std::abs(b.vx - 150.0f) < 1e-3f);
    QVERIFY(std::abs(b.x - (100.0f + 150.0f * t)) < 1e-2f);
    QVERIFY(std::abs(b.vy - (-500.0f + SnowballPhysics::kGravity * t)) < 1e-2f);
    QVERIFY2(b.y < 200.0f, "Snowball should still be rising early in the arc");
    QVERIFY(std::abs(b.rotation - 2.0f * t) < 1e-3f);

    // Gravity pulls a ball at rest downward.
    Snowball drop;
    drop.vy = 0.0f;
    for (int i = 0; i < 60; ++i) {
        SnowballPhysics::integrate(drop, kDt, 0.0f);
    }
    QVERIFY(std::abs(drop.vy - SnowballPhysics::kGravity) < 1.0f);
    QVERIFY(drop.y > 400.0f);

    // Wind drags horizontal velocity toward the local wind velocity.
    Snowball blown;
    blown.vx = 0.0f;
    blown.vy = 0.0f;
    for (int i = 0; i < 60; ++i) {
        SnowballPhysics::integrate(blown, kDt, 300.0f);
    }
    const float expectedVx = 300.0f * SnowballPhysics::kWindCoupling * 1.0f;
    QVERIFY2(std::abs(blown.vx - expectedVx) < 1e-2f,
             qPrintable(QStringLiteral("vx=%1 expected=%2").arg(blown.vx).arg(expectedVx)));
    QVERIFY(blown.x > 100.0f);
}

void TestLinuxSnow::testSnowballCraterMassConservation()
{
    // Pure crater carve: removed mass is exactly the sum of height reductions.
    std::vector<float> heights(40, 5.0f);
    double sumBefore = 0.0;
    for (float h : heights) {
        sumBefore += static_cast<double>(h);
    }
    const SnowballCraterResult crater =
        SnowballPhysics::carveCrater(heights.data(), nullptr, 40, 20, 8, 0.75f);
    double sumAfter = 0.0;
    for (float h : heights) {
        QVERIFY(h >= 0.0f);
        sumAfter += static_cast<double>(h);
    }
    QVERIFY2(crater.massRemoved > 1.0f, "Expected a non-trivial crater");
    QVERIFY(crater.centerRemoved > crater.massRemoved * 0.05f);
    QVERIFY2(std::abs((sumBefore - sumAfter) - static_cast<double>(crater.massRemoved)) < 1e-3,
             "Crater removed mass must equal the height-sum decrease");
    QVERIFY(heights[20] < heights[15]);
    QVERIFY(heights[15] < heights[12]);
    QVERIFY(std::abs(heights[0] - 5.0f) < 1e-6f);

    // Hidden bins are skipped (visibility mask).
    std::vector<float> hiddenHeights(40, 5.0f);
    std::vector<float> visibility(40, 1.0f);
    visibility[20] = 0.0f;
    const SnowballCraterResult hiddenCrater =
        SnowballPhysics::carveCrater(hiddenHeights.data(), visibility.data(), 40, 20, 6, 0.8f);
    QVERIFY(std::abs(hiddenHeights[20] - 5.0f) < 1e-6f);
    QVERIFY(hiddenCrater.massRemoved > 0.0f);

    // Snowball impact knocks snow off a window top into falling clumps, conserving mass.
    SnowSimulation sim;
    sim.setSeed(13579u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 800;
    cfg.fallSpeed = 0.65f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.accumulationHeightLimit = 40.0f;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = false; // isolate snowball knock-off clumps from ambient edge spill
    cfg.snowballEnabled = true;
    cfg.snowballScale = 1.0f;
    cfg.snowballThrowSpeed = 1.0f;
    cfg.snowballCooldownMs = 400;
    cfg.snowballArmTimeoutSec = 10;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("snowball-window");
    win.rect = QRectF(300.0, 300.0, 800.0, 300.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    GlobalSleighState sleigh;
    for (int f = 0; f < 150; ++f) {
        sim.step(1.0f / 60.0f, sleigh);
    }
    QVERIFY2(sim.surfaces().size() >= 2, "Expected window surface row");
    const AccumSurface &windowSurf = sim.surfaces()[1];
    QCOMPARE(windowSurf.kind, SurfaceKind::Window);

    int peakBin = -1;
    float peakHeight = 0.0f;
    for (size_t b = 0; b < windowSurf.heights.size(); ++b) {
        if (windowSurf.heights[b] > peakHeight) {
            peakHeight = windowSurf.heights[b];
            peakBin = static_cast<int>(b);
        }
    }
    QVERIFY2(peakBin >= 0 && peakHeight > 0.2f, "Expected seeded snow on the window top");

    // Lower the ambient density so flake deposits during the short impact window are negligible.
    SnowConfig lowDensity = cfg;
    lowDensity.flakeDensity = 50;
    lowDensity.fallSpeed = 0.1f;
    sim.applyConfig(lowDensity);

    auto windowMass = [&sim]() {
        double sum = 0.0;
        for (const AccumSurface &surf : sim.surfaces()) {
            if (surf.kind == SurfaceKind::Window) {
                for (float h : surf.heights) {
                    sum += static_cast<double>(h);
                }
            }
        }
        return sum;
    };
    auto clumpMass = [&sim]() {
        double sum = 0.0;
        for (const SnowClump &c : sim.clumps()) {
            sum += static_cast<double>(c.mass);
        }
        return sum;
    };

    const double windowBefore = windowMass();
    const double clumpBefore = clumpMass();
    const float impactX = windowSurf.localX +
                          (static_cast<float>(peakBin) + 0.5f) * SnowSimulation::kBinWidthPx;
    SnowballLaunch launch;
    launch.valid = true;
    launch.x = impactX;
    launch.y = 180.0f;
    launch.vx = 0.0f;
    launch.vy = 600.0f;
    launch.radius = SnowballPhysics::kBaseRadiusPx;
    QVERIFY(sim.throwSnowball(launch));
    QCOMPARE(static_cast<int>(sim.snowballs().size()), 1);

    for (int f = 0; f < 120 && !sim.snowballs().empty(); ++f) {
        sim.step(1.0f / 240.0f, sleigh);
    }
    QVERIFY2(sim.snowballs().empty(), "Snowball should burst on the window surface");
    QVERIFY2(sim.totalSnowballCraterMass() > 0.1f, "Expected crater mass to be carved");
    const double windowAfter = windowMass();
    const double clumpAfter = clumpMass();
    const double windowLoss = windowBefore - windowAfter;
    const double clumpDelta = clumpAfter - clumpBefore;
    QVERIFY2(windowAfter < windowBefore, "Snowball impact should carve window-top snow");
    QVERIFY2(clumpDelta > 0.1, "Carved window snow should become knocked-off clumps");
    QVERIFY2(std::abs(clumpDelta - static_cast<double>(sim.totalSnowballCraterMass())) < 1e-2,
             qPrintable(QStringLiteral("Clump mass %1 differs from crater mass %2")
                            .arg(clumpDelta, 0, 'f', 4)
                            .arg(sim.totalSnowballCraterMass(), 0, 'f', 4)));
    QVERIFY2(std::abs(windowLoss - static_cast<double>(sim.totalSnowballCraterMass())) < 0.5,
             qPrintable(QStringLiteral("Window loss %1 vs crater mass %2")
                            .arg(windowLoss, 0, 'f', 4)
                            .arg(sim.totalSnowballCraterMass(), 0, 'f', 4)));
    QVERIFY2(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps,
             "Snowball knock-off clumps must respect the clump cap");
    QVERIFY2(sim.instances().size() > static_cast<size_t>(sim.activeParticleCount()),
             "Impact should spray burst flakes");
}

void TestLinuxSnow::testSnowballArmCooldownAndTimeout()
{
    SnowballArmController controller;
    SnowballGestureConfig cfg;
    cfg.enabled = true;
    cfg.snowballScale = 1.2f;
    cfg.throwSpeed = 1.5f;
    cfg.cooldownMs = 400.0f;
    cfg.armTimeoutSec = 10.0f;
    controller.setConfig(cfg);
    QVERIFY(controller.arm());
    QVERIFY(controller.isArmed());
    QVERIFY(controller.acceptsInput());

    // Short click (< 8 px): launches upward from bottom-centre toward the cursor.
    QVERIFY(controller.pointerPress(1200.0f, 300.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(1201.0f, 300.0f));
    SnowballLaunch clickLaunch;
    QVERIFY(controller.pointerRelease(1202.0f, 300.0f, &clickLaunch));
    QVERIFY(clickLaunch.valid);
    QVERIFY(std::abs(clickLaunch.x - 960.0f) < 1e-3f);
    QVERIFY(clickLaunch.y > 1000.0f);
    QVERIFY2(clickLaunch.vy < 0.0f, "Click-to-throw must launch upward");
    QVERIFY2(clickLaunch.vx > 0.0f, "Click-to-throw must aim toward the cursor on the right");
    QVERIFY(std::abs(std::hypot(clickLaunch.vx, clickLaunch.vy) -
                     SnowballPhysics::kClickLaunchSpeed * cfg.throwSpeed) < 1.0f);
    QVERIFY(std::abs(clickLaunch.radius - SnowballPhysics::kBaseRadiusPx * cfg.snowballScale) < 1e-3f);
    QCOMPARE(controller.launchCount(), 1);

    // Cooldown blocks an immediate second throw.
    QVERIFY(controller.pointerPress(500.0f, 500.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(560.0f, 470.0f));
    SnowballLaunch blocked;
    QVERIFY(!controller.pointerRelease(600.0f, 440.0f, &blocked));
    QVERIFY(!blocked.valid);
    QCOMPARE(controller.launchCount(), 1);

    // Still inside cooldown after 0.39 s: blocked.
    controller.update(0.39f);
    QVERIFY(controller.pointerPress(500.0f, 500.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(560.0f, 470.0f));
    QVERIFY(!controller.pointerRelease(600.0f, 440.0f, &blocked));

    // Cooldown expires; drag vector launches from press point scaled by throwSpeed.
    controller.update(0.02f);
    QVERIFY(controller.cooldownRemaining() <= 0.0f);
    QVERIFY(controller.pointerPress(500.0f, 500.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(560.0f, 470.0f));
    SnowballLaunch dragLaunch;
    QVERIFY(controller.pointerRelease(600.0f, 440.0f, &dragLaunch));
    QVERIFY(dragLaunch.valid);
    QCOMPARE(dragLaunch.x, 500.0f);
    QCOMPARE(dragLaunch.y, 500.0f);
    const float expectedVx =
        (600.0f - 500.0f) * SnowballPhysics::kSlingshotSpeedPerPixel * cfg.throwSpeed;
    const float expectedVy =
        (440.0f - 500.0f) * SnowballPhysics::kSlingshotSpeedPerPixel * cfg.throwSpeed;
    QVERIFY(std::abs(dragLaunch.vx - expectedVx) < 1e-2f);
    QVERIFY(std::abs(dragLaunch.vy - expectedVy) < 1e-2f);
    QCOMPARE(controller.launchCount(), 2);

    // Auto-disarm after snowballArmTimeoutSec (from last arm).
    SnowballArmController timeoutController;
    timeoutController.setConfig(cfg);
    QVERIFY(timeoutController.arm());
    timeoutController.update(9.99f);
    QVERIFY(timeoutController.isArmed());
    QVERIFY(timeoutController.timeUntilAutoDisarm() > 0.0f);
    timeoutController.update(0.02f);
    QVERIFY(!timeoutController.isArmed());
    QVERIFY(!timeoutController.acceptsInput());
    QVERIFY(!timeoutController.pointerPress(100.0f, 100.0f, 1920.0f, 1080.0f));
}

void TestLinuxSnow::testSnowballRightClickDisarm()
{
    SnowballArmController controller;
    SnowballGestureConfig cfg;
    cfg.enabled = true;
    cfg.armTimeoutSec = 10.0f;
    controller.setConfig(cfg);
    QVERIFY(controller.arm());
    QVERIFY(controller.pointerPress(200.0f, 200.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.isPressed());
    QVERIFY(controller.rightClick());
    QVERIFY(!controller.isArmed());
    QVERIFY(!controller.acceptsInput());
    QVERIFY(!controller.isPressed());
    SnowballLaunch launch;
    QVERIFY(!controller.pointerRelease(300.0f, 300.0f, &launch));
    QVERIFY(!launch.valid);
    QCOMPARE(controller.launchCount(), 0);
    QVERIFY(!controller.rightClick());
}

void TestLinuxSnow::testSnowballZeroClickInterceptionWhenDisabledOrDisarmed()
{
    // Disabled: no arming, no input acceptance, no launches.
    SnowballArmController controller;
    SnowballGestureConfig cfg;
    cfg.enabled = false;
    cfg.armTimeoutSec = 10.0f;
    controller.setConfig(cfg);
    QVERIFY(!controller.isEnabled());
    QVERIFY(!controller.acceptsInput());
    QVERIFY(!controller.arm());
    QVERIFY(!controller.isArmed());
    SnowballLaunch launch;
    QVERIFY(!controller.pointerPress(100.0f, 100.0f, 1920.0f, 1080.0f));
    QVERIFY(!controller.pointerMove(200.0f, 150.0f));
    QVERIFY(!controller.pointerRelease(250.0f, 120.0f, &launch));
    QVERIFY(!controller.rightClick());
    QVERIFY(!launch.valid);
    QCOMPARE(controller.launchCount(), 0);
    QVERIFY(!controller.isPressed());

    // Enabled but disarmed: still zero input acceptance.
    cfg.enabled = true;
    controller.setConfig(cfg);
    QVERIFY(!controller.isArmed());
    QVERIFY(!controller.acceptsInput());
    QVERIFY(!controller.pointerPress(100.0f, 100.0f, 1920.0f, 1080.0f));
    QVERIFY(!controller.pointerMove(200.0f, 150.0f));
    QVERIFY(!controller.pointerRelease(250.0f, 120.0f, &launch));
    QVERIFY(!controller.rightClick());
    QVERIFY(!launch.valid);
    QVERIFY(!controller.isPressed());

    // Armed -> accepts input; disarm returns to zero interception.
    QVERIFY(controller.arm());
    QVERIFY(controller.acceptsInput());
    QVERIFY(controller.pointerPress(100.0f, 100.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.disarm());
    QVERIFY(!controller.acceptsInput());
    QVERIFY(!controller.pointerRelease(200.0f, 80.0f, &launch));
    QVERIFY(!launch.valid);

    // Disabling while armed immediately disarms.
    QVERIFY(controller.arm());
    QVERIFY(controller.isArmed());
    cfg.enabled = false;
    controller.setConfig(cfg);
    QVERIFY(!controller.isArmed());
    QVERIFY(!controller.acceptsInput());

    // Simulation-level guard: throws are ignored while snowballEnabled is false.
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 800.0, 600.0));
    SnowConfig disabledCfg;
    disabledCfg.snowballEnabled = false;
    sim.applyConfig(disabledCfg);
    launch = SnowballLaunch{};
    launch.valid = true;
    launch.x = 400.0f;
    launch.y = 300.0f;
    launch.vy = -500.0f;
    QVERIFY(!sim.throwSnowball(launch));
    QVERIFY(sim.snowballs().empty());
}

void TestLinuxSnow::testPresetMergePreservesCustomAccentColor()
{
    SnowConfig current;
    current.accentColorSync = false;
    current.customAccentColor = QStringLiteral("#ff5500");
    current.flakeDensity = 300;
    current.maxFps = 120;
    current.adaptiveQualityEnabled = true;

    SnowConfig blizzard;
    QVERIFY(SnowConfig::resolvePreset(QStringLiteral("Blizzard"), blizzard));
    const SnowConfig merged = SnowConfig::mergeWeatherPreset(blizzard, current);

    QCOMPARE(merged.flakeDensity, blizzard.flakeDensity);
    QCOMPARE(merged.windStrength, blizzard.windStrength);
    QCOMPARE(merged.accentColorSync, false);
    QCOMPARE(merged.customAccentColor, QStringLiteral("#ff5500"));
    QCOMPARE(merged.maxFps, 120);
    QCOMPARE(merged.adaptiveQualityEnabled, true);
}

namespace {

SnowConfig makeAllNonDefaultConfig()
{
    SnowConfig cfg;
    // Snow physics & visuals
    cfg.flakeDensity = 1234;
    cfg.flakeScale = 1.7f;
    cfg.snowflakeStyle = 2;
    cfg.fallSpeed = 1.6f;
    cfg.windStrength = 2.1f;
    cfg.windMode = 2;
    cfg.autoGustsEnabled = false;
    cfg.autoGustStrength = 1.5f;
    cfg.autoGustCooldownSec = 60.0f;
    cfg.autoGustDurationSec = 3.2f;
    cfg.parallaxDepth = 1.5f;

    // Dynamic weather cycle
    cfg.weatherCycleEnabled = true;
    cfg.weatherCyclePeriodMin = 35;
    cfg.weatherIntensityScale = 1.6f;
    cfg.weatherAllowBlizzard = false;

    // Mouse interactivity
    cfg.mouseRepulsionRadius = 140.0f;
    cfg.mouseRepulsionForce = 300.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.cursorShoveForce = 1.5f;
    cfg.cursorMeltEnabled = true;

    // Accumulation & weather interactions
    cfg.accumulationHeightLimit = 48.0f;
    cfg.accumulationGain = 1.8f;
    cfg.windowPileHeightLimit = 30.0f;
    cfg.persistAccumulation = false;
    cfg.taskbarOffset = 72;
    cfg.autoDetectTaskbar = false; // v14 ships auto-detect on; fixture stays non-default
    cfg.meltRate = 0.25f;
    cfg.linkMeltToFallRate = true;
    cfg.windowSnowEnabled = false;
    cfg.windowShakeAvalanche = false;
    cfg.windowSnowBoost = 2.0f;
    cfg.windowMeltScale = 0.5f;
    cfg.windowGustRetention = 0.55f;
    cfg.windowSlideEnabled = false;
    cfg.windowSlideScale = 1.6f;
    cfg.iciclesEnabled = false;
    cfg.topIciclesEnabled = false;
    cfg.windowIciclesEnabled = false;
    cfg.icicleScale = 1.8f;

    // Festive decorations
    cfg.lightsTop = false;
    cfg.lightsBottom = true;
    cfg.lightsLeft = true;
    cfg.lightsRight = true;
    cfg.activeWindowLightsEnabled = true;
    cfg.lightsTheme = 3;
    cfg.lightsPattern = 2;
    cfg.audioReactiveLightsEnabled = true;
    cfg.audioReactiveSensitivity = 2.0f;
    cfg.lightsScale = 1.7f;
    cfg.twinkleSpeed = 5.5f;
    cfg.lightsWindEnabled = false;
    cfg.cornerFrostOpacity = 0.6f;
    cfg.reindeerEnabled = false;
    cfg.reindeerIntervalSec = 120.0f;
    cfg.sleighScale = 2.5f;
    cfg.sleighGiftDropEnabled = false;
    cfg.giftMaxCount = 7;
    cfg.giftScale = 2.0f;
    cfg.giftFallSpeed = 1.8f;
    cfg.giftClickEnabled = false;

    // Snowball throwing
    cfg.snowballEnabled = true;
    cfg.snowballScale = 1.8f;
    cfg.snowballThrowSpeed = 1.7f;
    cfg.snowballCooldownMs = 900;
    cfg.snowballArmTimeoutSec = 45;

    cfg.treeEnabled = false;
    cfg.treeWindEnabled = false;
    cfg.treeScale = 2.8f;
    cfg.treeOnLeft = true;
    cfg.snowmanEnabled = false;
    cfg.snowmanWindEnabled = false;
    cfg.snowmanCorner = 2;
    cfg.overlayBrightness = 0.6f;

    // Seasonal / scheduled activation
    cfg.seasonalScheduleEnabled = true;
    cfg.scheduleStartMonth = 10;
    cfg.scheduleStartDay = 15;
    cfg.scheduleEndMonth = 2;
    cfg.scheduleEndDay = 20;

    // Power, KDE Plasma sync & media awareness
    cfg.maxFps = 144;
    cfg.vsyncEnabled = false;
    cfg.computeShaderEnabled = true;
    cfg.perfDebugEnabled = true;
    cfg.behindWindows = true;
    cfg.decorPrimaryOnly = true;
    cfg.powerAwareThrottling = false;
    cfg.pauseOnScreenLock = false;
    cfg.idleThrottleEnabled = false;
    cfg.idleTimeoutSec = 300;
    cfg.idleFpsCap = 50;
    cfg.autoPauseOnMedia = false;
    cfg.nightLightSync = false;
    cfg.accentColorSync = false;
    cfg.customAccentColor = QStringLiteral("#ff5500");
    cfg.activeWindowDimmingEnabled = false; // v14 ships dimming on; fixture stays non-default
    cfg.dimmedAppClasses = {QStringLiteral("customterm")};
    cfg.dimmedOverlayBrightness = 0.45f;
    cfg.batteryPreset = QStringLiteral("Cozy Cabin");
    cfg.excludedAppClasses = QStringLiteral("custom_app");

    // Adaptive quality
    cfg.adaptiveQualityEnabled = true;
    cfg.adaptiveQualityMinScale = 0.6f;
    cfg.adaptiveQualitySensitivity = 1.7f;

    // Real-weather sync (Open-Meteo)
    cfg.weatherSyncEnabled = true;
    cfg.weatherLatitude = QStringLiteral("45.5");
    cfg.weatherLongitude = QStringLiteral("13.25");
    cfg.weatherAutoLocate = true;
    cfg.weatherSyncIntervalMin = 90;
    cfg.weatherInfluence = 1.5f;
    cfg.tintDecorWithAccent = true;

    cfg.disabledMonitors = {QStringLiteral("DP-1")};
    MonitorOverride ov;
    ov.enabled = false;
    ov.behindWindowsMode = 2;
    ov.decorationsMode = 1;
    cfg.monitorOverrides.insert(QStringLiteral("DP-1"), ov);
    return cfg;
}

bool resolveBuiltInPreset(const QString &name, SnowConfig &out)
{
    bool isBuiltIn = false;
    if (!SnowConfig::resolvePreset(name, out, &isBuiltIn) || !isBuiltIn) {
        return false;
    }
    return true;
}

QStringList builtInPresetNamesWithAliases()
{
    QStringList names = SnowConfig::builtInPresetNames();
    names << QStringLiteral("Classic") << QStringLiteral("Default");
    return names;
}

} // namespace

void TestLinuxSnow::testPresetMergePreservesAllNonPresetFields()
{
    const SnowConfig defaults;
    const SnowConfig current = makeAllNonDefaultConfig();

    // Guard the fixture itself: every persisted field must actually differ from
    // its default, otherwise a dropped field could silently slip past equality.
    const QJsonObject defaultsJson = defaults.toJsonObject();
    const QJsonObject currentJson = current.toJsonObject();
    for (auto it = defaultsJson.constBegin(); it != defaultsJson.constEnd(); ++it) {
        if (it.key() == QLatin1String("configVersion")) {
            continue;
        }
        QVERIFY2(currentJson.value(it.key()) != it.value(),
                 qPrintable(QStringLiteral("non-default fixture left %1 at its default").arg(it.key())));
    }

    const QStringList names = builtInPresetNamesWithAliases();
    QCOMPARE(SnowConfig::builtInPresetNames().size(), 4);
    QCOMPARE(names.size(), 6);
    for (const QString &name : names) {
        SnowConfig preset;
        QVERIFY2(resolveBuiltInPreset(name, preset), qPrintable(name));

        // Independent mirror of the production preset-owned whitelist. All
        // other fields must remain exactly as they were in current.
        SnowConfig expected = current;
        expected.flakeDensity = preset.flakeDensity;
        expected.fallSpeed = preset.fallSpeed;
        expected.windStrength = preset.windStrength;
        expected.parallaxDepth = preset.parallaxDepth;
        expected.accumulationHeightLimit = preset.accumulationHeightLimit;
        expected.meltRate = preset.meltRate;
        expected.lightsTop = preset.lightsTop;
        expected.lightsTheme = preset.lightsTheme;
        expected.twinkleSpeed = preset.twinkleSpeed;

        const SnowConfig merged = SnowConfig::mergeWeatherPreset(preset, current);
        QVERIFY2(merged == expected,
                 qPrintable(QStringLiteral("preset %1 changed a non-preset field").arg(name)));
    }
}

void TestLinuxSnow::testPresetMergeCrossPresetNoLeak()
{
    const SnowConfig original = makeAllNonDefaultConfig();
    const QStringList names = builtInPresetNamesWithAliases();
    for (const QString &nameA : names) {
        SnowConfig presetA;
        QVERIFY2(resolveBuiltInPreset(nameA, presetA), qPrintable(nameA));
        const SnowConfig afterA = SnowConfig::mergeWeatherPreset(presetA, original);
        for (const QString &nameB : names) {
            SnowConfig presetB;
            QVERIFY2(resolveBuiltInPreset(nameB, presetB), qPrintable(nameB));
            const SnowConfig afterAThenB = SnowConfig::mergeWeatherPreset(presetB, afterA);
            const SnowConfig freshB = SnowConfig::mergeWeatherPreset(presetB, original);
            QVERIFY2(afterAThenB == freshB,
                     qPrintable(QStringLiteral("preset %1 leaked into %2").arg(nameA, nameB)));
        }
    }
}

void TestLinuxSnow::testPresetMergePreservesPreviouslyDroppedFields()
{
    SnowConfig current;
    current.windMode = 2;
    current.mouseRepulsionRadius = 150.0f;
    current.iciclesEnabled = false;
    current.lightsBottom = true;
    current.cornerFrostOpacity = 0.65f;
    current.lightsPattern = 2;

    for (const QString &name : builtInPresetNamesWithAliases()) {
        SnowConfig preset;
        QVERIFY2(resolveBuiltInPreset(name, preset), qPrintable(name));
        const SnowConfig merged = SnowConfig::mergeWeatherPreset(preset, current);
        QCOMPARE(merged.windMode, 2);
        QCOMPARE(merged.mouseRepulsionRadius, 150.0f);
        QCOMPARE(merged.iciclesEnabled, false);
        QCOMPARE(merged.lightsBottom, true);
        QCOMPARE(merged.cornerFrostOpacity, 0.65f);
        QCOMPARE(merged.lightsPattern, 2);
    }
}

void TestLinuxSnow::testCustomPresetOverlaySemantics()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray oldXdg = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());
    QVERIFY(QDir().mkpath(SnowConfig::customPresetsDir()));

    const SnowConfig current = makeAllNonDefaultConfig();
    const SnowConfig defaults;

    auto writePreset = [](const QString &name, const QJsonObject &obj) {
        QFile file(SnowConfig::customPresetsDir() + QLatin1Char('/') + name +
                   QStringLiteral(".json"));
        if (!file.open(QIODevice::WriteOnly)) {
            return false;
        }
        file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
        return true;
    };

    // 1. A partial preset overlays only the keys it contains. Absent keys,
    // including Config v12 and seasonal-schedule keys, stay at current values.
    QJsonObject minimal;
    minimal[QStringLiteral("flakeDensity")] = 250;
    minimal[QStringLiteral("maxFps")] = 90;
    minimal[QStringLiteral("windowSnowBoost")] = 2.25;
    minimal[QStringLiteral("snowballEnabled")] = false;
    minimal[QStringLiteral("weatherSyncIntervalMin")] = 45;
    minimal[QStringLiteral("unknownFutureKey")] = QStringLiteral("ignored");
    QVERIFY(writePreset(QStringLiteral("Minimal"), minimal));

    QJsonObject rawPreset;
    QVERIFY(SnowConfig::loadCustomPresetJson(QStringLiteral("Minimal"), &rawPreset));
    QCOMPARE(rawPreset, minimal);

    SnowConfig expected = current;
    expected.flakeDensity = 250;
    expected.maxFps = 90;
    expected.windowSnowBoost = 2.25f;
    expected.snowballEnabled = false;
    expected.weatherSyncIntervalMin = 45;

    const SnowConfig overlaid = SnowConfig::overlayCustomPresetJson(current, minimal);
    QVERIFY2(overlaid == expected, "overlay changed an absent or unknown field");
    QVERIFY2(current == makeAllNonDefaultConfig(), "overlay mutated the current config");

    // Explicit spot checks on v12 keys and schedule keys absent from the preset.
    QCOMPARE(overlaid.weatherCycleEnabled, current.weatherCycleEnabled);
    QCOMPARE(overlaid.weatherCyclePeriodMin, current.weatherCyclePeriodMin);
    QCOMPARE(overlaid.weatherIntensityScale, current.weatherIntensityScale);
    QCOMPARE(overlaid.weatherAllowBlizzard, current.weatherAllowBlizzard);
    QCOMPARE(overlaid.cursorShoveEnabled, current.cursorShoveEnabled);
    QCOMPARE(overlaid.cursorShoveForce, current.cursorShoveForce);
    QCOMPARE(overlaid.windowGustRetention, current.windowGustRetention);
    QCOMPARE(overlaid.windowSlideEnabled, current.windowSlideEnabled);
    QCOMPARE(overlaid.adaptiveQualityEnabled, current.adaptiveQualityEnabled);
    QCOMPARE(overlaid.weatherSyncEnabled, current.weatherSyncEnabled);
    QCOMPARE(overlaid.seasonalScheduleEnabled, current.seasonalScheduleEnabled);
    QCOMPARE(overlaid.scheduleStartMonth, current.scheduleStartMonth);
    QCOMPARE(overlaid.scheduleStartDay, current.scheduleStartDay);
    QCOMPARE(overlaid.scheduleEndMonth, current.scheduleEndMonth);
    QCOMPARE(overlaid.scheduleEndDay, current.scheduleEndDay);
    QCOMPARE(overlaid.snowballArmTimeoutSec, current.snowballArmTimeoutSec);
    QCOMPARE(overlaid.accumulationGain, current.accumulationGain);
    QCOMPARE(overlaid.persistAccumulation, current.persistAccumulation);
    QCOMPARE(overlaid.autoGustStrength, current.autoGustStrength);
    QCOMPARE(overlaid.autoGustCooldownSec, current.autoGustCooldownSec);
    QCOMPARE(overlaid.autoGustDurationSec, current.autoGustDurationSec);
    QCOMPARE(overlaid.windowPileHeightLimit, current.windowPileHeightLimit);

    // loadCustomPreset() keeps working for existing callers (defaults for absent keys).
    SnowConfig legacy;
    QVERIFY(SnowConfig::loadCustomPreset(QStringLiteral("Minimal"), legacy));
    QCOMPARE(legacy.flakeDensity, 250);
    QCOMPARE(legacy.scheduleStartMonth, defaults.scheduleStartMonth);

    // 2. Present keys apply, including schedule keys and legacy treeScale without
    // implicitly overwriting an absent sleighScale key.
    QJsonObject schedulePreset;
    schedulePreset[QStringLiteral("configVersion")] = 12;
    schedulePreset[QStringLiteral("lightsTheme")] = 1;
    schedulePreset[QStringLiteral("treeScale")] = 2.0;
    schedulePreset[QStringLiteral("seasonalScheduleEnabled")] = false;
    schedulePreset[QStringLiteral("scheduleStartMonth")] = 12;
    schedulePreset[QStringLiteral("scheduleStartDay")] = 5;
    schedulePreset[QStringLiteral("scheduleEndMonth")] = 12;
    schedulePreset[QStringLiteral("scheduleEndDay")] = 26;
    QVERIFY(writePreset(QStringLiteral("Schedule"), schedulePreset));
    const SnowConfig scheduleOverlay =
        SnowConfig::overlayCustomPresetJson(current, schedulePreset);
    QCOMPARE(scheduleOverlay.lightsTheme, 1);
    QCOMPARE(scheduleOverlay.treeScale, 2.0f);
    QCOMPARE(scheduleOverlay.sleighScale, current.sleighScale);
    QCOMPARE(scheduleOverlay.seasonalScheduleEnabled, false);
    QCOMPARE(scheduleOverlay.scheduleStartMonth, 12);
    QCOMPARE(scheduleOverlay.scheduleStartDay, 5);
    QCOMPARE(scheduleOverlay.scheduleEndMonth, 12);
    QCOMPARE(scheduleOverlay.scheduleEndDay, 26);
    QCOMPARE(scheduleOverlay.flakeDensity, current.flakeDensity);

    // 3. Clamping still applies to overlaid values.
    QJsonObject clampPreset;
    clampPreset[QStringLiteral("configVersion")] = 12;
    clampPreset[QStringLiteral("flakeDensity")] = 99999;
    clampPreset[QStringLiteral("maxFps")] = 999;
    clampPreset[QStringLiteral("windowGustRetention")] = 5.0;
    clampPreset[QStringLiteral("customAccentColor")] = QStringLiteral("not-a-color");
    clampPreset[QStringLiteral("lightsTheme")] = 42;
    QVERIFY(writePreset(QStringLiteral("Clamp"), clampPreset));
    const SnowConfig clamped = SnowConfig::overlayCustomPresetJson(current, clampPreset);
    QCOMPARE(clamped.flakeDensity, 4000);
    QCOMPARE(clamped.maxFps, 240);
    QCOMPARE(clamped.windowGustRetention, 1.0f);
    QCOMPARE(clamped.customAccentColor, QStringLiteral("#3daee9"));
    QCOMPARE(clamped.lightsTheme, 4);
    QCOMPARE(clamped.meltRate, current.meltRate);

    if (oldXdg.isEmpty()) {
        qunsetenv("XDG_CONFIG_HOME");
    } else {
        qputenv("XDG_CONFIG_HOME", oldXdg);
    }
}

void TestLinuxSnow::testSnowballComputeAndHorizontalDragParity()
{
    // 1. Snowball crater carving flags pending GPU height write and spawns clumps.
    SnowSimulation sim;
    sim.setSeed(9191u);
    sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
    SnowConfig cfg;
    cfg.flakeDensity = 400;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.snowballEnabled = true;
    cfg.windowSnowEnabled = true;
    cfg.windowSlideEnabled = true;
    cfg.windowShakeAvalanche = false;
    sim.applyConfig(cfg);
    sim.setComputeMode(true);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("craterWin");
    win.rect = QRectF(200.0, 260.0, 480.0, 320.0);
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);

    std::vector<float> seeded(sim.surfaces()[1].heights.size(), 14.0f);
    sim.syncGpuHeights(1, seeded.data(), static_cast<int>(seeded.size()));
    QCOMPARE(sim.consumeGpuHeightWriteMask(), 0u);

    SnowballLaunch launch;
    launch.valid = true;
    launch.x = 440.0f;
    launch.y = 220.0f;
    launch.vx = 0.0f;
    launch.vy = 900.0f;
    launch.radius = 12.0f;
    QVERIFY(sim.throwSnowball(launch));

    const GlobalSleighState idleSleigh;
    for (int i = 0; i < 12 && sim.totalSnowballCraterMass() <= 0.0f; ++i) {
        sim.stepGpuAux(1.0f / 60.0f, idleSleigh);
    }
    QVERIFY(sim.totalSnowballCraterMass() > 0.1f);
    QVERIFY((sim.consumeGpuHeightWriteMask() & (1u << 1)) != 0u);
    QVERIFY(!sim.clumps().empty());

    // 2. Horizontal window drag populates GPU drag-shed array in compute mode,
    //    and spawns clumps in CPU mode.
    for (int step = 1; step <= 4; ++step) {
        win.rect = QRectF(200.0 + step * 35.0, 260.0, 480.0, 320.0);
        win.delta = QPointF(35.0, 0.0);
        win.hasPrevious = true;
        sim.setWindowsGlobal({win});
    }
    std::array<float, SnowSimulation::kMaxSurfaces> dragShed{};
    sim.consumeGpuDragShed(dragShed);
    QVERIFY(dragShed[1] > 0.05f);

    SnowSimulation cpuSim;
    cpuSim.setSeed(9191u);
    cpuSim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
    cpuSim.applyConfig(cfg);
    WindowSurfaceInfo cpuWin;
    cpuWin.id = QStringLiteral("cpuDragWin");
    cpuWin.rect = QRectF(200.0, 260.0, 480.0, 320.0);
    cpuSim.setWindowsGlobal({cpuWin});
    cpuSim.syncGpuHeights(1, seeded.data(), static_cast<int>(seeded.size()));
    const int clumpsBeforeDrag = static_cast<int>(cpuSim.clumps().size());
    for (int step = 1; step <= 4; ++step) {
        cpuWin.rect = QRectF(200.0 + step * 35.0, 260.0, 480.0, 320.0);
        cpuWin.delta = QPointF(35.0, 0.0);
        cpuWin.hasPrevious = true;
        cpuSim.setWindowsGlobal({cpuWin});
    }
    QVERIFY(static_cast<int>(cpuSim.clumps().size()) > clumpsBeforeDrag);

    // 3. Verify snow_accum.comp has the synced CPU gust drift constants.
    const QString accumShaderPath =
        QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
            .absoluteFilePath(QStringLiteral("../resources/shaders/snow_accum.comp"));
    QFile accumFile(accumShaderPath);
    QVERIFY2(accumFile.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(accumShaderPath));
    const QString src = QString::fromUtf8(accumFile.readAll());
    QVERIFY(src.contains(QStringLiteral("uGustFactor > 0.08")));
    QVERIFY(src.contains(QStringLiteral("0.0068")));
    QVERIFY(src.contains(QStringLiteral("0.36")));
    QVERIFY(src.contains(QStringLiteral("0.15")));
    // Drift conservation: 2% loss during gusts, 4% while calm (mirrors CPU relaxSurfaces).
    QVERIFY(src.contains(QStringLiteral("gustActive ? 0.98 : 0.96")));
}

void TestLinuxSnow::testShippedDefaultsPinned()
{
    // Literal pin of every shipped SnowConfig default: every row documented in the
    // README "Config v14 Keys and Seasonal Schedule" table, the v14 keys, and the
    // remaining Config.h defaults. A deliberate default retune must update this
    // table, README.md and the affected fixtures together; accidental drift fails here.
    const SnowConfig d;

    QCOMPARE(SnowConfig::kConfigVersion, 14);
    QCOMPARE(d.toJsonObject().value(QStringLiteral("configVersion")).toInt(), 14);

    // Snow physics & visuals
    QCOMPARE(d.flakeDensity, 750);
    QCOMPARE(d.flakeScale, 1.0f);
    QCOMPARE(d.snowflakeStyle, 0);
    QCOMPARE(d.fallSpeed, 1.0f);
    QCOMPARE(d.windStrength, 1.0f);
    QCOMPARE(d.windMode, 0);
    QCOMPARE(d.autoGustsEnabled, true);
    QCOMPARE(d.autoGustStrength, 1.0f);
    QCOMPARE(d.autoGustCooldownSec, 45.0f);
    QCOMPARE(d.autoGustDurationSec, 4.2f);
    QCOMPARE(d.parallaxDepth, 1.0f);

    // Dynamic weather cycle
    QCOMPARE(d.weatherCycleEnabled, false);
    QCOMPARE(d.weatherCyclePeriodMin, 20);
    QCOMPARE(d.weatherIntensityScale, 1.0f);
    QCOMPARE(d.weatherAllowBlizzard, true);

    // Mouse interactivity
    QCOMPARE(d.mouseRepulsionRadius, 84.0f);
    QCOMPARE(d.mouseRepulsionForce, 860.0f);
    QCOMPARE(d.cursorAccumulationEnabled, true);
    QCOMPARE(d.cursorShoveEnabled, true);
    QCOMPARE(d.cursorShoveForce, 1.0f);
    QCOMPARE(d.cursorMeltEnabled, false);

    // Accumulation & window piling
    QCOMPARE(d.accumulationHeightLimit, 24.0f);
    QCOMPARE(d.accumulationGain, 1.0f);
    QCOMPARE(d.windowPileHeightLimit, 18.0f);
    QCOMPARE(d.persistAccumulation, true);
    QCOMPARE(d.taskbarOffset, 44);
    QCOMPARE(d.autoDetectTaskbar, true);
    QCOMPARE(d.meltRate, 0.012f);
    QCOMPARE(d.linkMeltToFallRate, false);
    QCOMPARE(d.windowSnowEnabled, true);
    QCOMPARE(d.windowShakeAvalanche, true);
    QCOMPARE(d.windowSnowBoost, 1.0f);
    QCOMPARE(d.windowMeltScale, 0.65f);
    QCOMPARE(d.windowGustRetention, 0.75f);
    QCOMPARE(d.windowSlideEnabled, true);
    QCOMPARE(d.windowSlideScale, 1.0f);
    QCOMPARE(d.iciclesEnabled, true);
    QCOMPARE(d.topIciclesEnabled, true);
    QCOMPARE(d.windowIciclesEnabled, true);
    QCOMPARE(d.icicleScale, 1.0f);

    // Festive decorations
    QCOMPARE(d.lightsTop, true);
    QCOMPARE(d.lightsBottom, false);
    QCOMPARE(d.lightsLeft, false);
    QCOMPARE(d.lightsRight, false);
    QCOMPARE(d.activeWindowLightsEnabled, false);
    QCOMPARE(d.lightsTheme, 0);
    QCOMPARE(d.lightsPattern, 0);
    QCOMPARE(d.audioReactiveLightsEnabled, false);
    QCOMPARE(d.audioReactiveSensitivity, 1.0f);
    QCOMPARE(d.lightsScale, 1.0f);
    QCOMPARE(d.twinkleSpeed, 2.4f);
    QCOMPARE(d.lightsWindEnabled, true);
    QCOMPARE(d.cornerFrostOpacity, 0.12f);
    QCOMPARE(d.reindeerEnabled, true);
    QCOMPARE(d.reindeerIntervalSec, 105.0f);
    QCOMPARE(d.sleighScale, 1.15f);
    QCOMPARE(d.sleighGiftDropEnabled, true);
    QCOMPARE(d.giftMaxCount, 4);
    QCOMPARE(d.giftScale, 1.0f);
    QCOMPARE(d.giftFallSpeed, 1.0f);
    QCOMPARE(d.giftClickEnabled, true);

    // Snowball throwing
    QCOMPARE(d.snowballEnabled, false);
    QCOMPARE(d.snowballScale, 1.0f);
    QCOMPARE(d.snowballThrowSpeed, 1.0f);
    QCOMPARE(d.snowballCooldownMs, 400);
    QCOMPARE(d.snowballArmTimeoutSec, 10);

    // Corner decor
    QCOMPARE(d.treeEnabled, true);
    QCOMPARE(d.treeWindEnabled, true);
    QCOMPARE(d.treeScale, 1.15f);
    QCOMPARE(d.treeOnLeft, false);
    QCOMPARE(d.snowmanEnabled, true);
    QCOMPARE(d.snowmanWindEnabled, true);
    QCOMPARE(d.snowmanCorner, 0);
    QCOMPARE(d.overlayBrightness, 1.0f);

    // Seasonal schedule
    QCOMPARE(d.seasonalScheduleEnabled, false);
    QCOMPARE(d.scheduleStartMonth, 11);
    QCOMPARE(d.scheduleStartDay, 1);
    QCOMPARE(d.scheduleEndMonth, 1);
    QCOMPARE(d.scheduleEndDay, 31);

    // Power, KDE Plasma sync & media awareness
    QCOMPARE(d.maxFps, 0);
    QCOMPARE(d.vsyncEnabled, true);
    QCOMPARE(d.computeShaderEnabled, false);
    QCOMPARE(d.perfDebugEnabled, false);
    QCOMPARE(d.behindWindows, false);
    QCOMPARE(d.decorPrimaryOnly, false);
    QCOMPARE(d.powerAwareThrottling, true);
    QCOMPARE(d.pauseOnScreenLock, true);
    QCOMPARE(d.idleThrottleEnabled, true);
    QCOMPARE(d.idleTimeoutSec, 120);
    QCOMPARE(d.idleFpsCap, 30);
    QCOMPARE(d.autoPauseOnMedia, true);
    QCOMPARE(d.nightLightSync, true);
    QCOMPARE(d.accentColorSync, true);
    QCOMPARE(d.customAccentColor, QStringLiteral("#3daee9"));
    QCOMPARE(d.tintDecorWithAccent, false);
    QCOMPARE(d.activeWindowDimmingEnabled, true);
    QVERIFY(d.dimmedAppClasses ==
            QStringList({QStringLiteral("konsole"), QStringLiteral("alacritty"),
                         QStringLiteral("kitty"), QStringLiteral("code"),
                         QStringLiteral("kdevelop"), QStringLiteral("jetbrains-*")}));
    QCOMPARE(d.dimmedOverlayBrightness, 0.55f);
    QCOMPARE(d.batteryPreset, QString());
    QCOMPARE(d.excludedAppClasses, QStringLiteral("mpv, vlc, kodi, steam_app_*"));

    // Adaptive quality
    QCOMPARE(d.adaptiveQualityEnabled, false);
    QCOMPARE(d.adaptiveQualityMinScale, 0.45f);
    QCOMPARE(d.adaptiveQualitySensitivity, 1.0f);

    // Real-weather sync
    QCOMPARE(d.weatherSyncEnabled, false);
    QCOMPARE(d.weatherLatitude, QString());
    QCOMPARE(d.weatherLongitude, QString());
    QCOMPARE(d.weatherAutoLocate, false);
    QCOMPARE(d.weatherSyncIntervalMin, 30);
    QCOMPARE(d.weatherInfluence, 1.0f);

    // Monitor lists
    QVERIFY(d.disabledMonitors.isEmpty());
    QVERIFY(d.monitorOverrides.isEmpty());
}

void TestLinuxSnow::testConfigLimitsMatchHistoricalBounds()
{
    // Shared bounds equal the previously hardcoded literals in Config.cpp and the units.
    QCOMPARE(config_limits::kWeatherCyclePeriodMinMinutes, 5);
    QCOMPARE(config_limits::kWeatherCyclePeriodMaxMinutes, 60);
    QCOMPARE(config_limits::kWeatherIntensityScaleMin, 0.5f);
    QCOMPARE(config_limits::kWeatherIntensityScaleMax, 2.0f);

    QCOMPARE(config_limits::kAdaptiveQualityMinScaleMin, 0.3f);
    QCOMPARE(config_limits::kAdaptiveQualityMinScaleMax, 1.0f);
    QCOMPARE(config_limits::kAdaptiveQualitySensitivityMin, 0.5f);
    QCOMPARE(config_limits::kAdaptiveQualitySensitivityMax, 2.0f);

    QCOMPARE(config_limits::kSnowballScaleMin, 0.5f);
    QCOMPARE(config_limits::kSnowballScaleMax, 2.0f);
    QCOMPARE(config_limits::kSnowballThrowSpeedMin, 0.5f);
    QCOMPARE(config_limits::kSnowballThrowSpeedMax, 2.0f);
    QCOMPARE(config_limits::kSnowballCooldownMsMin, 100);
    QCOMPARE(config_limits::kSnowballCooldownMsMax, 2000);
    QCOMPARE(config_limits::kSnowballArmTimeoutSecMin, 5);
    QCOMPARE(config_limits::kSnowballArmTimeoutSecMax, 60);

    QCOMPARE(config_limits::kWeatherSyncIntervalMinMinutes, 15);
    QCOMPARE(config_limits::kWeatherSyncIntervalMaxMinutes, 180);
    QCOMPARE(config_limits::kWeatherInfluenceMin, 0.2f);
    QCOMPARE(config_limits::kWeatherInfluenceMax, 2.0f);
    QCOMPARE(config_limits::kWeatherInfluenceMappingMin, 0.0f);
    QCOMPARE(config_limits::kWeatherInfluenceMappingMax, 2.0f);

    QCOMPARE(config_limits::kWindowSnowBoostMin, 0.5f);
    QCOMPARE(config_limits::kWindowSnowBoostMax, 3.0f);
    QCOMPARE(config_limits::kWindowMeltScaleMin, 0.3f);
    QCOMPARE(config_limits::kWindowMeltScaleMax, 1.0f);
    QCOMPARE(config_limits::kWindowGustRetentionMin, 0.0f);
    QCOMPARE(config_limits::kWindowGustRetentionMax, 1.0f);
    QCOMPARE(config_limits::kWindowSlideScaleMin, 0.5f);
    QCOMPARE(config_limits::kWindowSlideScaleMax, 2.0f);

    QCOMPARE(config_limits::kCursorShoveForceMin, 0.2f);
    QCOMPARE(config_limits::kCursorShoveForceMax, 2.0f);

    QCOMPARE(config_limits::kAccumulationGainMin, 0.35f);
    QCOMPARE(config_limits::kAccumulationGainMax, 2.5f);
    QCOMPARE(config_limits::kAutoGustStrengthMin, 0.25f);
    QCOMPARE(config_limits::kAutoGustStrengthMax, 2.0f);
    QCOMPARE(config_limits::kAutoGustCooldownSecMin, 8.0f);
    QCOMPARE(config_limits::kAutoGustCooldownSecMax, 180.0f);
    QCOMPARE(config_limits::kAutoGustDurationSecMin, 1.0f);
    QCOMPARE(config_limits::kAutoGustDurationSecMax, 10.0f);
    QCOMPARE(config_limits::kWindowPileHeightLimitMin, 0.0f);
    QCOMPARE(config_limits::kWindowPileHeightLimitMax, 120.0f);

    // Modifier bounds keep their historical public values and names.
    QCOMPARE(weather_modifier_bounds::kMinDensityScale, 0.2f);
    QCOMPARE(weather_modifier_bounds::kMaxDensityScale, 3.0f);
    QCOMPARE(weather_modifier_bounds::kMinFallSpeedScale, 0.25f);
    QCOMPARE(weather_modifier_bounds::kMaxFallSpeedScale, 3.0f);
    QCOMPARE(weather_modifier_bounds::kMinWindScale, 0.05f);
    QCOMPARE(weather_modifier_bounds::kMaxWindScale, 4.0f);
    QCOMPARE(weather_modifier_bounds::kMinGustScale, 0.05f);
    QCOMPARE(weather_modifier_bounds::kMaxGustScale, 4.0f);
    QCOMPARE(weather_modifier_bounds::kMinAccumScale, 0.2f);
    QCOMPARE(weather_modifier_bounds::kMaxAccumScale, 3.0f);
    QCOMPARE(weather_modifier_bounds::kMinDecorationDetailScale, 0.1f);
    QCOMPARE(weather_modifier_bounds::kMaxDecorationDetailScale, 1.0f);
    QCOMPARE(weather_modifier_bounds::kMinDensityScale, config_limits::kModifierMinDensityScale);
    QCOMPARE(weather_modifier_bounds::kMaxDensityScale, config_limits::kModifierMaxDensityScale);
    QCOMPARE(weather_modifier_bounds::kMinFallSpeedScale, config_limits::kModifierMinFallSpeedScale);
    QCOMPARE(weather_modifier_bounds::kMaxFallSpeedScale, config_limits::kModifierMaxFallSpeedScale);
    QCOMPARE(weather_modifier_bounds::kMinWindScale, config_limits::kModifierMinWindScale);
    QCOMPARE(weather_modifier_bounds::kMaxWindScale, config_limits::kModifierMaxWindScale);
    QCOMPARE(weather_modifier_bounds::kMinGustScale, config_limits::kModifierMinGustScale);
    QCOMPARE(weather_modifier_bounds::kMaxGustScale, config_limits::kModifierMaxGustScale);
    QCOMPARE(weather_modifier_bounds::kMinAccumScale, config_limits::kModifierMinAccumScale);
    QCOMPARE(weather_modifier_bounds::kMaxAccumScale, config_limits::kModifierMaxAccumScale);
    QCOMPARE(weather_modifier_bounds::kMinDecorationDetailScale,
             config_limits::kModifierMinDecorationDetailScale);
    QCOMPARE(weather_modifier_bounds::kMaxDecorationDetailScale,
             config_limits::kModifierMaxDecorationDetailScale);

    // SnowConfig::clamp() accepts exact boundary values unchanged.
    SnowConfig cfg;
    cfg.weatherCyclePeriodMin = config_limits::kWeatherCyclePeriodMinMinutes;
    cfg.weatherIntensityScale = config_limits::kWeatherIntensityScaleMin;
    cfg.cursorShoveForce = config_limits::kCursorShoveForceMin;
    cfg.windowSnowBoost = config_limits::kWindowSnowBoostMin;
    cfg.windowMeltScale = config_limits::kWindowMeltScaleMin;
    cfg.windowGustRetention = config_limits::kWindowGustRetentionMin;
    cfg.windowSlideScale = config_limits::kWindowSlideScaleMin;
    cfg.snowballScale = config_limits::kSnowballScaleMin;
    cfg.snowballThrowSpeed = config_limits::kSnowballThrowSpeedMin;
    cfg.snowballCooldownMs = config_limits::kSnowballCooldownMsMin;
    cfg.snowballArmTimeoutSec = config_limits::kSnowballArmTimeoutSecMin;
    cfg.adaptiveQualityMinScale = config_limits::kAdaptiveQualityMinScaleMin;
    cfg.adaptiveQualitySensitivity = config_limits::kAdaptiveQualitySensitivityMin;
    cfg.weatherSyncIntervalMin = config_limits::kWeatherSyncIntervalMinMinutes;
    cfg.weatherInfluence = config_limits::kWeatherInfluenceMin;
    cfg.accumulationGain = config_limits::kAccumulationGainMin;
    cfg.autoGustStrength = config_limits::kAutoGustStrengthMin;
    cfg.autoGustCooldownSec = config_limits::kAutoGustCooldownSecMin;
    cfg.autoGustDurationSec = config_limits::kAutoGustDurationSecMin;
    cfg.windowPileHeightLimit = config_limits::kWindowPileHeightLimitMin;
    cfg.clamp();
    QCOMPARE(cfg.weatherCyclePeriodMin, 5);
    QCOMPARE(cfg.weatherIntensityScale, 0.5f);
    QCOMPARE(cfg.cursorShoveForce, 0.2f);
    QCOMPARE(cfg.windowSnowBoost, 0.5f);
    QCOMPARE(cfg.windowMeltScale, 0.3f);
    QCOMPARE(cfg.windowGustRetention, 0.0f);
    QCOMPARE(cfg.windowSlideScale, 0.5f);
    QCOMPARE(cfg.snowballScale, 0.5f);
    QCOMPARE(cfg.snowballThrowSpeed, 0.5f);
    QCOMPARE(cfg.snowballCooldownMs, 100);
    QCOMPARE(cfg.snowballArmTimeoutSec, 5);
    QCOMPARE(cfg.adaptiveQualityMinScale, 0.3f);
    QCOMPARE(cfg.adaptiveQualitySensitivity, 0.5f);
    QCOMPARE(cfg.weatherSyncIntervalMin, 15);
    QCOMPARE(cfg.weatherInfluence, 0.2f);
    QCOMPARE(cfg.accumulationGain, 0.35f);
    QCOMPARE(cfg.autoGustStrength, 0.25f);
    QCOMPARE(cfg.autoGustCooldownSec, 8.0f);
    QCOMPARE(cfg.autoGustDurationSec, 1.0f);
    QCOMPARE(cfg.windowPileHeightLimit, 0.0f);

    cfg.weatherCyclePeriodMin = config_limits::kWeatherCyclePeriodMaxMinutes;
    cfg.weatherIntensityScale = config_limits::kWeatherIntensityScaleMax;
    cfg.cursorShoveForce = config_limits::kCursorShoveForceMax;
    cfg.windowSnowBoost = config_limits::kWindowSnowBoostMax;
    cfg.windowMeltScale = config_limits::kWindowMeltScaleMax;
    cfg.windowGustRetention = config_limits::kWindowGustRetentionMax;
    cfg.windowSlideScale = config_limits::kWindowSlideScaleMax;
    cfg.snowballScale = config_limits::kSnowballScaleMax;
    cfg.snowballThrowSpeed = config_limits::kSnowballThrowSpeedMax;
    cfg.snowballCooldownMs = config_limits::kSnowballCooldownMsMax;
    cfg.snowballArmTimeoutSec = config_limits::kSnowballArmTimeoutSecMax;
    cfg.adaptiveQualityMinScale = config_limits::kAdaptiveQualityMinScaleMax;
    cfg.adaptiveQualitySensitivity = config_limits::kAdaptiveQualitySensitivityMax;
    cfg.weatherSyncIntervalMin = config_limits::kWeatherSyncIntervalMaxMinutes;
    cfg.weatherInfluence = config_limits::kWeatherInfluenceMax;
    cfg.accumulationGain = config_limits::kAccumulationGainMax;
    cfg.autoGustStrength = config_limits::kAutoGustStrengthMax;
    cfg.autoGustCooldownSec = config_limits::kAutoGustCooldownSecMax;
    cfg.autoGustDurationSec = config_limits::kAutoGustDurationSecMax;
    cfg.windowPileHeightLimit = config_limits::kWindowPileHeightLimitMax;
    cfg.clamp();
    QCOMPARE(cfg.weatherCyclePeriodMin, 60);
    QCOMPARE(cfg.weatherIntensityScale, 2.0f);
    QCOMPARE(cfg.cursorShoveForce, 2.0f);
    QCOMPARE(cfg.windowSnowBoost, 3.0f);
    QCOMPARE(cfg.windowMeltScale, 1.0f);
    QCOMPARE(cfg.windowGustRetention, 1.0f);
    QCOMPARE(cfg.windowSlideScale, 2.0f);
    QCOMPARE(cfg.snowballScale, 2.0f);
    QCOMPARE(cfg.snowballThrowSpeed, 2.0f);
    QCOMPARE(cfg.snowballCooldownMs, 2000);
    QCOMPARE(cfg.snowballArmTimeoutSec, 60);
    QCOMPARE(cfg.adaptiveQualityMinScale, 1.0f);
    QCOMPARE(cfg.adaptiveQualitySensitivity, 2.0f);
    QCOMPARE(cfg.weatherSyncIntervalMin, 180);
    QCOMPARE(cfg.weatherInfluence, 2.0f);
    QCOMPARE(cfg.accumulationGain, 2.5f);
    QCOMPARE(cfg.autoGustStrength, 2.0f);
    QCOMPARE(cfg.autoGustCooldownSec, 180.0f);
    QCOMPARE(cfg.autoGustDurationSec, 10.0f);
    QCOMPARE(cfg.windowPileHeightLimit, 120.0f);

    // SnowballArmController::setConfig() consumes the same snowball bounds.
    SnowballGestureConfig gesture;
    gesture.enabled = false;
    gesture.snowballScale = 0.0f;
    gesture.throwSpeed = 0.0f;
    gesture.cooldownMs = 1.0f;
    gesture.armTimeoutSec = 1.0f;
    SnowballArmController controller;
    controller.setConfig(gesture);
    QCOMPARE(controller.config().snowballScale, 0.5f);
    QCOMPARE(controller.config().throwSpeed, 0.5f);
    QCOMPARE(controller.config().cooldownMs, 100.0f);
    QCOMPARE(controller.config().armTimeoutSec, 5.0f);
    gesture.snowballScale = 99.0f;
    gesture.throwSpeed = 99.0f;
    gesture.cooldownMs = 99999.0f;
    gesture.armTimeoutSec = 999.0f;
    controller.setConfig(gesture);
    QCOMPARE(controller.config().snowballScale, 2.0f);
    QCOMPARE(controller.config().throwSpeed, 2.0f);
    QCOMPARE(controller.config().cooldownMs, 2000.0f);
    QCOMPARE(controller.config().armTimeoutSec, 60.0f);
}

void TestLinuxSnow::testSnowballSharedLaunchMath()
{
    // Shared clamp leaves sub-limit velocities untouched and caps over-limit vectors.
    float vx = 0.0f;
    float vy = -1200.0f;
    SnowballPhysics::clampLaunchSpeed(vx, vy);
    QCOMPARE(vx, 0.0f);
    QCOMPARE(vy, -1200.0f);

    vx = 0.0f;
    vy = -SnowballPhysics::kMaxLaunchSpeed;
    SnowballPhysics::clampLaunchSpeed(vx, vy);
    QCOMPARE(vx, 0.0f);
    QCOMPARE(vy, -SnowballPhysics::kMaxLaunchSpeed);

    vx = 4000.0f;
    vy = 0.0f;
    SnowballPhysics::clampLaunchSpeed(vx, vy);
    QVERIFY(std::abs(vx - SnowballPhysics::kMaxLaunchSpeed) < 1e-2f);
    QCOMPARE(vy, 0.0f);

    // 3-4-5 direction preserved when clamping a diagonal velocity.
    vx = 3000.0f;
    vy = 4000.0f;
    SnowballPhysics::clampLaunchSpeed(vx, vy);
    QVERIFY(std::abs(vx - 1920.0f) < 1e-2f);
    QVERIFY(std::abs(vy - 2560.0f) < 1e-2f);
    QVERIFY(std::abs(std::hypot(vx, vy) - SnowballPhysics::kMaxLaunchSpeed) < 1e-2f);

    // Shared slingshot velocity helper scales by throwSpeed then clamps.
    const SnowballPhysics::SnowballVec2 slow =
        SnowballPhysics::slingshotVelocity(100.0f, -50.0f, 1.0f);
    QCOMPARE(slow.x, 500.0f);
    QCOMPARE(slow.y, -250.0f);
    const SnowballPhysics::SnowballVec2 fast =
        SnowballPhysics::slingshotVelocity(100.0f, -50.0f, 2.0f);
    QCOMPARE(fast.x, 1000.0f);
    QCOMPARE(fast.y, -500.0f);
    const SnowballPhysics::SnowballVec2 capped =
        SnowballPhysics::slingshotVelocity(1000.0f, 0.0f, 2.0f);
    QVERIFY(std::abs(capped.x - SnowballPhysics::kMaxLaunchSpeed) < 1e-2f);
    QCOMPARE(capped.y, 0.0f);

    // Shared ballistic preview point uses kGravity.
    const SnowballPhysics::SnowballVec2 point =
        SnowballPhysics::ballisticPoint(10.0f, 20.0f, 100.0f, -200.0f, 0.5f);
    QVERIFY(std::abs(point.x - 60.0f) < 1e-3f);
    QVERIFY(std::abs(point.y - 32.5f) < 1e-3f);

    // Controller drag launch uses the shared clamp (900 px * 5 * 2.0 > kMaxLaunchSpeed).
    SnowballArmController controller;
    SnowballGestureConfig gesture;
    gesture.enabled = true;
    gesture.snowballScale = 1.0f;
    gesture.throwSpeed = 2.0f;
    gesture.cooldownMs = 100.0f;
    gesture.armTimeoutSec = 10.0f;
    controller.setConfig(gesture);
    QVERIFY(controller.arm());
    QVERIFY(controller.pointerPress(100.0f, 100.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(1000.0f, 100.0f));
    SnowballLaunch launch;
    QVERIFY(controller.pointerRelease(1000.0f, 100.0f, &launch));
    QVERIFY(launch.valid);
    QVERIFY(std::abs(launch.vx - SnowballPhysics::kMaxLaunchSpeed) < 1e-2f);
    QVERIFY(std::abs(launch.vy) < 1e-3f);

    // Simulation launch uses the same clamp: (4000, 3000) has speed 5000 -> scale 0.64.
    SnowSimulation sim;
    sim.resize(QRectF(0.0, 0.0, 800.0, 600.0));
    SnowConfig simConfig;
    simConfig.snowballEnabled = true;
    sim.applyConfig(simConfig);
    SnowballLaunch simLaunch;
    simLaunch.valid = true;
    simLaunch.x = 400.0f;
    simLaunch.y = 300.0f;
    simLaunch.vx = 4000.0f;
    simLaunch.vy = 3000.0f;
    simLaunch.radius = SnowballPhysics::kBaseRadiusPx;
    QVERIFY(sim.throwSnowball(simLaunch));
    QCOMPARE(static_cast<int>(sim.snowballs().size()), 1);
    const Snowball &simBall = sim.snowballs().front();
    QVERIFY(std::abs(simBall.vx - 2560.0f) < 0.05f);
    QVERIFY(std::abs(simBall.vy - 1920.0f) < 0.05f);
}

void TestLinuxSnow::testWindowResizeWideningAndShrinkConservation()
{
    struct MassStats {
        double surface = 0.0;
        double window = 0.0;
        double clumps = 0.0;
        double buffered = 0.0;
        double total = 0.0;
    };
    auto stats = [](const SnowSimulation &sim) {
        MassStats out;
        for (size_t i = 0; i < sim.surfaces().size(); ++i) {
            double rowSum = 0.0;
            for (float h : sim.surfaces()[i].heights) {
                rowSum += static_cast<double>(h);
            }
            out.surface += rowSum;
            if (i == 1) {
                out.window = rowSum;
            }
        }
        for (const SnowClump &c : sim.clumps()) {
            out.clumps += static_cast<double>(c.mass);
        }
        out.buffered = static_cast<double>(sim.bufferedSlideMass());
        out.total = out.surface + out.clumps + out.buffered;
        return out;
    };
    auto makeSim = [](bool slideEnabled, SnowSimulation &sim) {
        sim.setSeed(1357u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        SnowConfig cfg;
        cfg.flakeDensity = 100;
        cfg.fallSpeed = 0.2f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = false;
        cfg.windowSlideEnabled = slideEnabled;
        cfg.windowSlideScale = 1.25f;
        cfg.accumulationHeightLimit = 24.0f;
        sim.applyConfig(cfg);
        WindowSurfaceInfo win;
        win.id = QStringLiteral("resize-conserve-window");
        win.rect = QRectF(300.0, 240.0, 900.0, 420.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        return win;
    };

    // Widening with slide-off enabled: resampleHeights must clamp the interpolation gain back to
    // the source row mass instead of creating mass (~2x here from endpoint-preserving widening).
    for (int mode = 0; mode < 2; ++mode) {
        const bool slideEnabled = (mode == 0);
        SnowSimulation sim;
        WindowSurfaceInfo win = makeSim(slideEnabled, sim);
        QVERIFY(sim.surfaces().size() >= 2);
        const int binsBefore = static_cast<int>(sim.surfaces()[1].heights.size());
        QVERIFY(binsBefore >= 10);
        std::vector<float> seeded(static_cast<size_t>(binsBefore), 2.0f);
        sim.syncGpuHeights(1, seeded.data(), binsBefore);
        const MassStats before = stats(sim);
        const float spawnedBefore = sim.totalClumpMassSpawned();

        win.rect = QRectF(300.0, 240.0, 1500.0, 420.0);
        sim.setWindowsGlobal({win});
        const MassStats after = stats(sim);
        QVERIFY2(sim.surfaces().size() >= 2 && sim.surfaces()[1].heights.size() > 4 &&
                     sim.surfaces()[1].heights.size() > static_cast<size_t>(binsBefore),
                 "Expected widening to increase the window bin count");
        QVERIFY2(std::abs(after.window - before.window) <= 1e-3,
                 qPrintable(QStringLiteral("Widening (slide=%1) changed window mass: before=%2 "
                                           "after=%3")
                                .arg(slideEnabled ? 1 : 0)
                                .arg(before.window, 0, 'f', 6)
                                .arg(after.window, 0, 'f', 6)));
        QVERIFY2(after.window < before.window * 1.001,
                 "Widening must not create window snow mass");
        QVERIFY2(std::abs(after.total - before.total) <= 1e-3,
                 qPrintable(QStringLiteral("Widening (slide=%1) broke total conservation: "
                                           "before=%2 after=%3")
                                .arg(slideEnabled ? 1 : 0)
                                .arg(before.total, 0, 'f', 6)
                                .arg(after.total, 0, 'f', 6)));
        QVERIFY2(sim.clumps().empty(), "Widening must not spawn resize-loss clumps");
        QCOMPARE(sim.totalClumpMassSpawned(), spawnedBefore);
        qInfo().noquote() << QStringLiteral("widening conservation (slide=%1): bins=%2->%3 "
                                             "window=%4->%5 total=%6->%7 clumps=%8")
                                 .arg(slideEnabled ? 1 : 0)
                                 .arg(binsBefore)
                                 .arg(sim.surfaces()[1].heights.size())
                                 .arg(before.window, 0, 'f', 4)
                                 .arg(after.window, 0, 'f', 4)
                                 .arg(before.total, 0, 'f', 4)
                                 .arg(after.total, 0, 'f', 4)
                                 .arg(sim.clumps().size());
    }

    // Shrinking with slide-off enabled: the existing resample-loss clump path must still
    // conserve total mass.
    {
        SnowSimulation sim;
        WindowSurfaceInfo win = makeSim(true, sim);
        QVERIFY(sim.surfaces().size() >= 2);
        const int binsBefore = static_cast<int>(sim.surfaces()[1].heights.size());
        std::vector<float> seeded(static_cast<size_t>(binsBefore), 2.0f);
        sim.syncGpuHeights(1, seeded.data(), binsBefore);
        const MassStats before = stats(sim);
        const float spawnedBefore = sim.totalClumpMassSpawned();

        win.rect = QRectF(300.0, 240.0, 430.0, 420.0);
        sim.setWindowsGlobal({win});
        const MassStats after = stats(sim);
        const double surfaceLoss = before.surface - after.surface;
        const double clumpDelta = after.clumps - before.clumps;
        const double bufferedReleased = before.buffered - after.buffered;
        const double spawnedDelta =
            static_cast<double>(sim.totalClumpMassSpawned() - spawnedBefore);
        QVERIFY2(surfaceLoss > 0.1, "Expected shrinking to drop window surface mass");
        QVERIFY2(clumpDelta > 0.1, "Expected shrink loss to become clumps");
        QVERIFY2(!sim.clumps().empty(), "Expected shrink loss clumps to exist");
        QVERIFY2(sim.clumps().size() <= SnowSimulation::kMaxSnowClumps,
                 "Shrink clump count exceeded the pool cap");
        QVERIFY2(std::abs(after.total - before.total) <= 1e-3,
                 qPrintable(QStringLiteral("Shrinking broke total conservation: before=%1 "
                                           "after=%2 surfaceLoss=%3 clumpDelta=%4")
                                .arg(before.total, 0, 'f', 6)
                                .arg(after.total, 0, 'f', 6)
                                .arg(surfaceLoss, 0, 'f', 6)
                                .arg(clumpDelta, 0, 'f', 6)));
        QVERIFY2(std::abs(spawnedDelta - (surfaceLoss + bufferedReleased)) <=
                     std::max(1e-2, surfaceLoss * 1e-3),
                 "Spawned clump mass should match shrink surface loss");
        qInfo().noquote() << QStringLiteral("shrinking conservation: bins=%1->%2 "
                                             "surfaceLoss=%3 clumpDelta=%4 total=%5->%6")
                                 .arg(binsBefore)
                                 .arg(sim.surfaces()[1].heights.size())
                                 .arg(surfaceLoss, 0, 'f', 4)
                                 .arg(clumpDelta, 0, 'f', 4)
                                 .arg(before.total, 0, 'f', 4)
                                 .arg(after.total, 0, 'f', 4);
    }

    // Shrinking with slide-off disabled: resample loss must transfer to the taskbar row with no
    // clumps and no mass lost.
    {
        SnowSimulation sim;
        WindowSurfaceInfo win = makeSim(false, sim);
        QVERIFY(sim.surfaces().size() >= 2);
        const int binsBefore = static_cast<int>(sim.surfaces()[1].heights.size());
        std::vector<float> seeded(static_cast<size_t>(binsBefore), 2.0f);
        sim.syncGpuHeights(1, seeded.data(), binsBefore);
        const MassStats before = stats(sim);
        double bottomBefore = 0.0;
        for (float h : sim.surfaces()[0].heights) {
            bottomBefore += static_cast<double>(h);
        }
        const float spawnedBefore = sim.totalClumpMassSpawned();

        win.rect = QRectF(300.0, 240.0, 430.0, 420.0);
        sim.setWindowsGlobal({win});
        const MassStats after = stats(sim);
        double bottomAfter = 0.0;
        for (float h : sim.surfaces()[0].heights) {
            bottomAfter += static_cast<double>(h);
        }
        const double windowLoss = before.window - after.window;
        const double bottomGain = bottomAfter - bottomBefore;
        QVERIFY2(windowLoss > 0.1, "Expected shrink with slide disabled to lose window mass");
        QVERIFY2(bottomGain > 0.1,
                 "Expected shrink loss with slide disabled to transfer to the taskbar row");
        QVERIFY2(std::abs(bottomGain - windowLoss) <= 1e-3,
                 qPrintable(QStringLiteral("Shrink taskbar transfer mismatch: windowLoss=%1 "
                                           "bottomGain=%2")
                                .arg(windowLoss, 0, 'f', 6)
                                .arg(bottomGain, 0, 'f', 6)));
        QVERIFY2(std::abs(after.surface - before.surface) <= 1e-3,
                 "Shrink taskbar transfer should move mass from window to bottom inside surfaces");
        QVERIFY2(sim.clumps().empty(),
                 "windowSlideEnabled=false shrink must not spawn clumps");
        QCOMPARE(sim.totalClumpMassSpawned(), spawnedBefore);
        QVERIFY2(std::abs(after.total - before.total) <= 1e-3,
                 "Shrink taskbar transfer broke total conservation");
        qInfo().noquote() << QStringLiteral("shrinking slide-disabled: bins=%1->%2 "
                                             "windowLoss=%3 bottomGain=%4 total=%5->%6")
                                 .arg(binsBefore)
                                 .arg(sim.surfaces()[1].heights.size())
                                 .arg(windowLoss, 0, 'f', 4)
                                 .arg(bottomGain, 0, 'f', 4)
                                 .arg(before.total, 0, 'f', 4)
                                 .arg(after.total, 0, 'f', 4);
    }
}

void TestLinuxSnow::testWindowDragShedSlideDisabledToTaskbar()
{
    SnowSimulation sim;
    sim.setSeed(77u);
    sim.resize(QRectF(0.0, 0.0, 1280.0, 720.0));
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("drag-shed-slide-off-window");
    win.rect = QRectF(200.0, 220.0, 480.0, 320.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
    QVERIFY(bins >= 24);
    std::vector<float> seeded(static_cast<size_t>(bins), 6.0f);
    sim.syncGpuHeights(1, seeded.data(), bins);
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);

    auto rowMass = [](const AccumSurface &surf) {
        double sum = 0.0;
        for (float h : surf.heights) {
            sum += static_cast<double>(h);
        }
        return sum;
    };
    const int trailingBins = 6;
    double trailingBefore = 0.0;
    for (int b = 0; b < trailingBins; ++b) {
        trailingBefore += static_cast<double>(sim.surfaces()[1].heights[static_cast<size_t>(b)]);
    }
    const double windowBefore = rowMass(sim.surfaces()[1]);
    const double bottomBefore = rowMass(sim.surfaces()[0]);

    // Rapid horizontal drag right without reversing direction sheds the trailing left edge.
    for (int step = 1; step <= 6; ++step) {
        win.rect = QRectF(200.0 + static_cast<qreal>(step) * 35.0, 220.0, 480.0, 320.0);
        win.delta = QPointF(35.0, 0.0);
        win.hasPrevious = true;
        sim.setWindowsGlobal({win});
        QVERIFY2(sim.clumps().empty(),
                 "windowSlideEnabled=false drag-shed must not spawn clumps");
        QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
        QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    }

    double trailingAfter = 0.0;
    for (int b = 0; b < trailingBins; ++b) {
        trailingAfter += static_cast<double>(sim.surfaces()[1].heights[static_cast<size_t>(b)]);
    }
    const double windowAfter = rowMass(sim.surfaces()[1]);
    const double bottomAfter = rowMass(sim.surfaces()[0]);
    const double windowLoss = windowBefore - windowAfter;
    const double bottomGain = bottomAfter - bottomBefore;
    QVERIFY2(trailingAfter < trailingBefore * 0.85,
             qPrintable(QStringLiteral("Trailing edge did not shed enough: before=%1 after=%2")
                            .arg(trailingBefore, 0, 'f', 3)
                            .arg(trailingAfter, 0, 'f', 3)));
    QVERIFY2(windowLoss > 0.1, "Expected drag-shed to remove window mass");
    QVERIFY2(bottomGain > 0.1,
             "Expected drag-shed loss with slide disabled to land on the taskbar row");
    QVERIFY2(std::abs(bottomGain - windowLoss) <= 1e-3,
             qPrintable(QStringLiteral("Drag-shed loss was not fully transferred to taskbar: "
                                       "windowLoss=%1 bottomGain=%2")
                            .arg(windowLoss, 0, 'f', 6)
                            .arg(bottomGain, 0, 'f', 6)));
    QVERIFY2(std::abs((windowAfter + bottomAfter) - (windowBefore + bottomBefore)) <= 1e-3,
             "Drag-shed with slide disabled must conserve window+taskbar mass");
    QVERIFY2(sim.clumps().empty(), "Drag-shed with slide disabled left clumps");
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    qInfo().noquote() << QStringLiteral("drag-shed slide-disabled: trailing=%1->%2 "
                                         "windowLoss=%3 bottomGain=%4 clumps=%5")
                             .arg(trailingBefore, 0, 'f', 3)
                             .arg(trailingAfter, 0, 'f', 3)
                             .arg(windowLoss, 0, 'f', 4)
                             .arg(bottomGain, 0, 'f', 4)
                             .arg(sim.clumps().size());
}

void TestLinuxSnow::testComputeUpwardDragScoop()
{
    OffscreenComputeGl gl;
    if (!gl.init()) {
        REQUIRE_COMPUTE_OR_SKIP(gl.requiredFailure());
    }
    QByteArray shaderError;
    const GLuint simProgram =
        gl.compileCompute(resolveShaderPath("snow_sim.comp"), shaderError);
    QVERIFY2(simProgram != 0, shaderError.constData());

    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.accumulationHeightLimit = 24.0f;

    SnowSimulation sim;
    sim.setSeed(42u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    sim.setComputeMode(true);
    sim.applyConfig(cfg);
    WindowSurfaceInfo win;
    win.id = QStringLiteral("scoop-window");
    win.rect = QRectF(300.0, 400.0, 600.0, 300.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    sim.clearAccumulation();
    QVERIFY(sim.surfaces().size() >= 2);
    QCOMPARE(sim.surfaces()[1].localY, 400.0f);
    QCOMPARE(sim.surfaces()[1].prevLocalY, 400.0f);

    // CPU step() semantics: a window moved up between frames keeps prevLocalY at the old
    // titlebar Y during the frame (so rising edges scoop flakes) and advances at frame end.
    SnowSimulation cpuSim;
    cpuSim.setSeed(42u);
    cpuSim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    cpuSim.applyConfig(cfg);
    WindowSurfaceInfo cpuWin = win;
    cpuSim.setWindowsGlobal({cpuWin});
    cpuSim.clearAccumulation();
    cpuWin.rect = QRectF(300.0, 360.0, 600.0, 300.0);
    cpuWin.delta = QPointF(0.0, -40.0);
    cpuWin.hasPrevious = true;
    cpuSim.setWindowsGlobal({cpuWin});
    QCOMPARE(cpuSim.surfaces()[1].localY, 360.0f);
    QCOMPARE(cpuSim.surfaces()[1].prevLocalY, 400.0f);
    GlobalSleighState sleigh;
    cpuSim.step(1.0f / 60.0f, sleigh);
    QCOMPARE(cpuSim.surfaces()[1].prevLocalY, 360.0f);

    // Compute-mode frame ordering: move the window up, run stepGpuAux, then upload the
    // surface snapshot the GPU would receive. stepGpuAux must NOT have advanced prevLocalY.
    win.rect = QRectF(300.0, 360.0, 600.0, 300.0);
    win.delta = QPointF(0.0, -40.0);
    win.hasPrevious = true;
    sim.setWindowsGlobal({win});
    QCOMPARE(sim.surfaces()[1].localY, 360.0f);
    QCOMPARE(sim.surfaces()[1].prevLocalY, 400.0f);
    sim.stepGpuAux(1.0f / 60.0f, sleigh);
    QVERIFY2(sim.surfaces()[1].prevLocalY == 400.0f,
             "stepGpuAux must keep the pre-move prevLocalY for the GPU surface upload");
    QVERIFY2(sim.surfaces()[1].prevLocalY != sim.surfaces()[1].localY,
             "Compute upload must see prevLocalY != localY after an upward window move");

    constexpr float kDt = 1.0f / 60.0f;
    auto dispatch = [&](float rectPrevLocalY) -> std::pair<double, GLenum> {
        const auto &surfaces = sim.surfaces();
        const int rows = static_cast<int>(surfaces.size());
        const int maxBins = sim.maxBins();
        const size_t totalCells = static_cast<size_t>(rows) * static_cast<size_t>(maxBins);
        std::vector<GpuParticleRaw> particles(1);
        GpuParticleRaw &part = particles[0];
        part.posVel[0] = 400.0f; // directly above the rising titlebar (x inside window span)
        part.posVel[1] = 390.0f; // between old top 400 and new top 360
        part.posVel[2] = 0.0f;
        part.posVel[3] = 0.0f;
        part.phys[0] = 60.0f;
        part.phys[1] = 8.0f;
        part.phys[2] = 0.0f;
        part.phys[3] = 0.0f;
        part.style[0] = 1.0f;
        part.style[1] = 0.5f;
        part.style[2] = 0.0f;
        part.style[3] = 1.5f;
        part.extra[0] = 0.0f; // flutterAmp
        part.extra[1] = 0.5f; // depth
        part.extra[2] = 2.0f; // layer 2 (window-accepting layer)
        part.extra[3] = 0.0f;
        std::vector<SnowInstanceRaw> instances(1);
        std::vector<GpuSurfaceRaw> gsurfs(static_cast<size_t>(rows));
        for (int row = 0; row < rows; ++row) {
            const AccumSurface &s = surfaces[static_cast<size_t>(row)];
            gsurfs[static_cast<size_t>(row)].rect[0] = s.localX;
            gsurfs[static_cast<size_t>(row)].rect[1] = s.localY;
            gsurfs[static_cast<size_t>(row)].rect[2] = s.width;
            gsurfs[static_cast<size_t>(row)].rect[3] = s.prevLocalY;
            gsurfs[static_cast<size_t>(row)].meta[0] = static_cast<int>(s.heights.size());
            gsurfs[static_cast<size_t>(row)].meta[1] = 1;
            gsurfs[static_cast<size_t>(row)].meta[2] = (s.kind == SurfaceKind::CursorCap) ? 1 : 0;
            gsurfs[static_cast<size_t>(row)].meta[3] = 0;
        }
        if (rows > 1) {
            gsurfs[1].rect[3] = rectPrevLocalY;
        }
        std::vector<GLuint> deposits(totalCells, 0u);
        std::vector<float> heights(totalCells * 2, 0.0f);
        std::vector<float> visibility(totalCells, 0.0f);
        for (int row = 0; row < rows; ++row) {
            const AccumSurface &s = surfaces[static_cast<size_t>(row)];
            const int bins = std::min<int>(maxBins, static_cast<int>(s.heights.size()));
            for (int b = 0; b < bins; ++b) {
                const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(maxBins) +
                                   static_cast<size_t>(b);
                heights[idx * 2 + 0] = s.heights[static_cast<size_t>(b)];
                visibility[idx] = (static_cast<size_t>(b) < s.visibility.size())
                                      ? s.visibility[static_cast<size_t>(b)]
                                      : 0.0f;
            }
        }
        constexpr GLenum kShaderStorageBuffer = 0x90D2;
        constexpr GLenum kDynamicCopy = 0x88EA;
        constexpr GLenum kDynamicDraw = 0x88E8;
        GLuint buffers[6] = {};
        gl.pGenBuffers(6, buffers);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[0]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(particles.size() * sizeof(GpuParticleRaw)),
                       particles.data(), kDynamicCopy);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(instances.size() * sizeof(SnowInstanceRaw)),
                       instances.data(), kDynamicCopy);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(gsurfs.size() * sizeof(GpuSurfaceRaw)),
                       gsurfs.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                       deposits.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[4]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                       heights.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[5]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                       visibility.data(), kDynamicDraw);
        for (GLuint i = 0; i < 6; ++i) {
            gl.pBindBufferBase(kShaderStorageBuffer, i, buffers[i]);
        }
        gl.pUseProgram(simProgram);
        auto u = [&](const char *name) { return gl.pGetUniformLocation(simProgram, name); };
        gl.pUniform1ui(u("uParticleCount"), 1u);
        gl.pUniform1f(u("uDt"), kDt);
        gl.pUniform1f(u("uTime"), sim.shaderTime());
        gl.pUniform1ui(u("uFrameSeed"), 1u);
        gl.pUniform2f(u("uScreenSize"), 1920.0f, 1080.0f);
        gl.pUniform1i(u("uSurfaceCount"), rows);
        gl.pUniform1i(u("uMaxBins"), maxBins);
        gl.pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
        gl.pUniform1f(u("uFallSpeed"), cfg.fallSpeed);
        gl.pUniform1f(u("uFlakeScale"), 1.0f);
        gl.pUniform1f(u("uWindStrength"), 0.0f);
        gl.pUniform1f(u("uAccumScale"), 1.0f);
        gl.pUniform1f(u("uTimeWindBase"), 0.0f);
        gl.pUniform1f(u("uParallaxFactor"), cfg.parallaxDepth);
        gl.pUniform1f(u("uRelaxFactor"),
                      std::clamp(1.0f - std::exp(-3.4f * kDt), 0.0f, 0.24f));
        gl.pUniform1f(u("uAccumLimit"), cfg.accumulationHeightLimit);
        gl.pUniform1i(u("uWindowSnowEnabled"), 1);
        gl.pUniform1ui(u("uWindowDepositLayerMask"),
                       static_cast<GLuint>(SnowSimulation::kWindowDepositLayerMask));
        gl.pUniform1f(u("uWindowDepositBoost"),
                      SnowSimulation::kBaseWindowDepositBoost * cfg.windowSnowBoost);
        gl.pUniform1i(u("uWindowSlideEnabled"), 0);
        gl.pUniform1i(u("uSlideEventOffset"), -1);
        gl.pUniform1i(u("uCursorActive"), 0);
        gl.pUniform2f(u("uCursorPos"), 0.0f, 0.0f);
        gl.pUniform2f(u("uCursorVel"), 0.0f, 0.0f);
        gl.pUniform1f(u("uRepulsionRadius"), cfg.mouseRepulsionRadius);
        gl.pUniform1f(u("uRepulsionForce"), 0.0f);

        gl.pDispatchCompute(1, 1, 1);
        gl.pFinish();
        gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
        gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                             static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                             deposits.data());
        gl.pBindBuffer(kShaderStorageBuffer, 0);
        const GLenum err = gl.pGetError();
        gl.pDeleteBuffers(6, buffers);

        double windowDeposit = 0.0;
        if (rows > 1) {
            for (int b = 0; b < maxBins; ++b) {
                windowDeposit +=
                    static_cast<double>(deposits[static_cast<size_t>(maxBins) + static_cast<size_t>(b)]) *
                    0.001;
            }
        }
        return {windowDeposit, err};
    };

    // Pre-advance snapshot carries pre-move prevLocalY=400: the rising titlebar sweeps the
    // controlled flake at y=390 and deposits it on the window row.
    const auto fresh = dispatch(sim.surfaces()[1].prevLocalY);
    QVERIFY2(fresh.second == GL_NO_ERROR, "Compute sim dispatch produced a GL error");
    QVERIFY2(fresh.first > 0.5,
             qPrintable(QStringLiteral("Compute mode did not scoop flake above rising titlebar: "
                                       "windowDeposit=%1")
                            .arg(fresh.first, 0, 'f', 4)));

    // After the backend uploads the pre-move snapshot, advanceGpuPrevLocalY() moves prevLocalY to
    // localY and marks surfaces dirty once; a second call on static surfaces is a no-op.
    sim.consumeSurfacesDirty();
    sim.advanceGpuPrevLocalY();
    QCOMPARE(sim.surfaces()[1].prevLocalY, sim.surfaces()[1].localY);
    QCOMPARE(sim.surfaces()[1].prevLocalY, 360.0f);
    QVERIFY2(sim.consumeSurfacesDirty(),
             "advanceGpuPrevLocalY should mark moved surfaces dirty for the next snapshot");
    QVERIFY2(!sim.consumeSurfacesDirty(), "consumeSurfacesDirty should clear the dirty flag");
    sim.advanceGpuPrevLocalY();
    QVERIFY2(!sim.consumeSurfacesDirty(),
             "advanceGpuPrevLocalY should not dirty already-synchronized surfaces");

    const auto advanced = dispatch(sim.surfaces()[1].prevLocalY);
    QVERIFY2(advanced.second == GL_NO_ERROR, "Post-advance compute dispatch GL error");
    QVERIFY2(advanced.first <= 1e-6,
             qPrintable(QStringLiteral("Post-advance snapshot should not re-scoop the same flake: "
                                       "windowDeposit=%1")
                            .arg(advanced.first, 0, 'f', 4)));

    qInfo().noquote() << QStringLiteral("compute upward scoop: preMovePrevY=400 "
                                         "postStepPrevY=%1 preAdvanceDeposit=%2 advancedDeposit=%3")
                             .arg(sim.surfaces()[1].localY, 0, 'f', 2)
                             .arg(fresh.first, 0, 'f', 4)
                             .arg(advanced.first, 0, 'f', 4);
    gl.pDeleteProgram(simProgram);
}

void TestLinuxSnow::testComputeBottomRowRelaxParity()
{
    OffscreenComputeGl gl;
    if (!gl.init()) {
        REQUIRE_COMPUTE_OR_SKIP(gl.requiredFailure());
    }
    QByteArray shaderError;
    const GLuint accumProgram =
        gl.compileCompute(resolveShaderPath("snow_accum.comp"), shaderError);
    QVERIFY2(accumProgram != 0, shaderError.constData());

    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 1.0f;
    cfg.windMode = 1; // deterministic left -> right drift
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;

    SnowSimulation cpuSim;
    cpuSim.setSeed(31337u);
    cpuSim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    cpuSim.applyConfig(cfg);
    QVERIFY(!cpuSim.surfaces().empty());
    QCOMPARE(cpuSim.surfaces()[0].kind, SurfaceKind::Bottom);
    const int bins = static_cast<int>(cpuSim.surfaces()[0].heights.size());
    QVERIFY(bins >= 900);
    const float bottomY = cpuSim.surfaces()[0].localY;
    const float limit = cfg.accumulationHeightLimit;
    constexpr float kSpikeHeight = 80.0f;
    constexpr int kSpikeCount = 10;
    constexpr int kSpikeSpacing = 96;
    constexpr int kSpikeStart = 48;
    std::vector<float> seeded(static_cast<size_t>(bins), 0.0f);
    for (int s = 0; s < kSpikeCount; ++s) {
        seeded[static_cast<size_t>(kSpikeStart + s * kSpikeSpacing)] = kSpikeHeight;
    }
    const double seedTotal =
        static_cast<double>(kSpikeCount) * static_cast<double>(kSpikeHeight);
    cpuSim.syncGpuHeights(0, seeded.data(), bins);

    constexpr float kDt = 1.0f / 30.0f;
    GlobalSleighState sleigh;
    cpuSim.step(kDt, sleigh);
    double cpuTotal = 0.0;
    float cpuMax = 0.0f;
    for (float h : cpuSim.surfaces()[0].heights) {
        cpuTotal += static_cast<double>(h);
        cpuMax = std::max(cpuMax, h);
    }
    QVERIFY2(cpuMax > limit + 1.0f,
             "Expected CPU bottom relaxation to retain heights above the accumulation limit");
    const float cpuTime = cpuSim.shaderTime();
    const float cpuWindBase = cpuSim.currentTimeWindBase();

    // GPU relax pass: seed the bottom row at the same above-limit heights and dispatch pass 1
    // (relax/blow-off/store) directly. Pass 1 previously clamped row 0 to uAccumLimit, silently
    // truncating the tall spikes; the Wave A fix keeps the bottom row unclamped.
    const int maxBins = bins;
    constexpr GLenum kShaderStorageBuffer = 0x90D2;
    constexpr GLenum kDynamicDraw = 0x88E8;
    constexpr GLenum kTexture2d = 0x0DE1;
    constexpr GLenum kRg32f = 0x8230;
    constexpr GLenum kReadOnly = 0x88B8;
    constexpr GLenum kWriteOnly = 0x88B9;
    GpuSurfaceRaw gsurf{};
    gsurf.rect[0] = 0.0f;
    gsurf.rect[1] = bottomY;
    gsurf.rect[2] = 1920.0f;
    gsurf.rect[3] = bottomY;
    gsurf.meta[0] = bins;
    gsurf.meta[1] = 1;
    gsurf.meta[2] = 0;
    gsurf.meta[3] = 0;
    const size_t totalCells = static_cast<size_t>(maxBins);
    std::vector<GLuint> deposits(totalCells, 0u);
    std::vector<float> heights(totalCells * 2, 0.0f);
    for (int b = 0; b < bins; ++b) {
        // Pass 1 reads .y (written by pass 0) and writes .x.
        heights[static_cast<size_t>(b) * 2 + 0] = seeded[static_cast<size_t>(b)];
        heights[static_cast<size_t>(b) * 2 + 1] = seeded[static_cast<size_t>(b)];
    }
    std::vector<float> visibility(totalCells, 1.0f);
    std::vector<float> backupHeights(totalCells * 2, 0.0f);
    std::vector<GLuint> backupDeposits(totalCells, 0u);

    GLuint buffers[6] = {};
    gl.pGenBuffers(6, buffers);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[0]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(sizeof(GpuSurfaceRaw)), &gsurf, kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                   deposits.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                   heights.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                   visibility.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[4]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                   backupHeights.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[5]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                   backupDeposits.data(), kDynamicDraw);
    for (GLuint i = 0; i < 6; ++i) {
        gl.pBindBufferBase(kShaderStorageBuffer, 2 + i, buffers[i]);
    }
    GLuint heightTex = 0;
    gl.pGenTextures(1, &heightTex);
    gl.pBindTexture(kTexture2d, heightTex);
    gl.pTexStorage2D(kTexture2d, 1, kRg32f, maxBins, 1);
    gl.pBindImageTexture(0, heightTex, 0, 0, 0, kWriteOnly, kRg32f);

    gl.pUseProgram(accumProgram);
    auto u = [&](const char *name) { return gl.pGetUniformLocation(accumProgram, name); };
    gl.pUniform1i(u("uSurfaceCount"), 1);
    gl.pUniform1i(u("uMaxBins"), maxBins);
    gl.pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
    gl.pUniform1f(u("uDt"), kDt);
    gl.pUniform1f(u("uTime"), cpuTime);
    gl.pUniform1f(u("uTimeWindBase"), cpuWindBase);
    gl.pUniform1f(u("uWindStrength"), cfg.windStrength);
    gl.pUniform1f(u("uMeltStep"), 0.0f);
    gl.pUniform1f(u("uWindowMeltScale"), cfg.windowMeltScale);
    gl.pUniform1f(u("uGustFactor"), 0.0f);
    gl.pUniform1f(u("uAccumLimit"), limit);
    gl.pUniform1i(u("uCursorActive"), 0);
    gl.pUniform1f(u("uPlowRadius"), 0.0f);
    gl.pUniform1f(u("uCursorShoveForce"), 0.0f);
    gl.pUniform1i(u("uCursorShoveEnabled"), 0);
    gl.pUniform1ui(u("uAvalancheRowBits"), 0u);
    gl.pUniform1i(u("uForceStore"), 1);
    gl.pUniform1i(u("uExtraDepositCount"), 0);
    gl.pUniform1i(u("uExtraRowDepositCount"), 0);
    gl.pUniform1i(u("uWindowSlideEnabled"), 0);
    gl.pUniform1i(u("uSlideEventOffset"), -1);
    gl.pUniform1i(u("uPass"), 1);

    const GLuint groups = static_cast<GLuint>((maxBins + 127) / 128);
    gl.pDispatchCompute(groups, 1, 1);
    gl.pFinish();
    gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
    gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                         static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                         heights.data());
    gl.pBindBuffer(kShaderStorageBuffer, 0);
    const GLenum err = gl.pGetError();
    gl.pBindImageTexture(0, 0, 0, 0, 0, kReadOnly, kRg32f);
    gl.pDeleteTextures(1, &heightTex);
    gl.pDeleteBuffers(6, buffers);
    gl.pDeleteProgram(accumProgram);

    double gpuTotal = 0.0;
    for (int b = 0; b < bins; ++b) {
        gpuTotal += static_cast<double>(heights[static_cast<size_t>(b) * 2 + 0]);
    }
    QVERIFY2(err == 0, qPrintable(QStringLiteral("Bottom row compute dispatch GL error: %1").arg(err)));

    const float relaxRate = std::clamp(12.5f * kDt, 0.0f, 0.24f);
    const float maxSlope = 0.52f;
    const double neighborNew = static_cast<double>((kSpikeHeight - maxSlope) * relaxRate);
    const double centerNew =
        static_cast<double>(kSpikeHeight) - 2.0 * neighborNew;
    const double centerClamped = std::min(centerNew, static_cast<double>(limit));
    const double legacyClampedTotal =
        static_cast<double>(kSpikeCount) * (centerClamped + 2.0 * neighborNew);
    QVERIFY2(gpuTotal > legacyClampedTotal + 10.0,
             qPrintable(QStringLiteral("GPU bottom row was clamped away: gpu=%1 legacyClamp=%2")
                            .arg(gpuTotal, 0, 'f', 4)
                            .arg(legacyClampedTotal, 0, 'f', 4)));
    QVERIFY2(cpuTotal > legacyClampedTotal + 10.0,
             qPrintable(QStringLiteral("CPU bottom row unexpectedly near legacy clamp: cpu=%1 "
                                       "legacyClamp=%2")
                            .arg(cpuTotal, 0, 'f', 4)
                            .arg(legacyClampedTotal, 0, 'f', 4)));
    const double relDiff = std::abs(gpuTotal - cpuTotal) /
                           std::max(1.0, 0.5 * (gpuTotal + cpuTotal));
    QVERIFY2(relDiff <= 0.05,
             qPrintable(QStringLiteral("Bottom row relax parity mismatch: cpu=%1 gpu=%2 "
                                       "relDiff=%3%%")
                            .arg(cpuTotal, 0, 'f', 4)
                            .arg(gpuTotal, 0, 'f', 4)
                            .arg(relDiff * 100.0, 0, 'f', 3)));
    QVERIFY2(gpuTotal >= cpuTotal - 1.0,
             qPrintable(QStringLiteral("GPU bottom total dropped below CPU: cpu=%1 gpu=%2")
                            .arg(cpuTotal, 0, 'f', 4)
                            .arg(gpuTotal, 0, 'f', 4)));
    qInfo().noquote() << QStringLiteral("bottom relax parity: seed=%1 cpu=%2 gpu=%3 "
                                         "legacyClamp=%4 relDiffPct=%5 cpuMax=%6")
                             .arg(seedTotal, 0, 'f', 3)
                             .arg(cpuTotal, 0, 'f', 4)
                             .arg(gpuTotal, 0, 'f', 4)
                             .arg(legacyClampedTotal, 0, 'f', 4)
                             .arg(relDiff * 100.0, 0, 'f', 3)
                             .arg(cpuMax, 0, 'f', 3);
}

void TestLinuxSnow::testComputePass0BottomRowNoClamp()
{
    // Pass 0 previously clamped row 0 to uAccumLimit, silently deleting taskbar mass
    // that the CPU relax path deliberately keeps above the limit. The fix keeps the
    // bottom row unclamped while window rows still clamp, routing their over-limit
    // excess to the taskbar deposits (10% atmospheric loss) when slide-off is disabled.
    OffscreenComputeGl gl;
    if (!gl.init()) {
        REQUIRE_COMPUTE_OR_SKIP(gl.requiredFailure());
    }
    QByteArray shaderError;
    const GLuint accumProgram =
        gl.compileCompute(resolveShaderPath("snow_accum.comp"), shaderError);
    QVERIFY2(accumProgram != 0, shaderError.constData());

    constexpr int kBins = 64;
    constexpr float kLimit = 24.0f;
    constexpr float kSeedH = 80.0f;
    GpuSurfaceRaw surfaces[2];
    surfaces[0].rect[0] = 0.0f;
    surfaces[0].rect[1] = 1040.0f;
    surfaces[0].rect[2] = 128.0f;
    surfaces[0].rect[3] = 1040.0f;
    surfaces[0].meta[0] = kBins;
    surfaces[0].meta[1] = 1;
    surfaces[0].meta[2] = 0;
    surfaces[0].meta[3] = 0;
    surfaces[1].rect[0] = 0.0f;
    surfaces[1].rect[1] = 300.0f;
    surfaces[1].rect[2] = 128.0f;
    surfaces[1].rect[3] = 300.0f;
    surfaces[1].meta[0] = kBins;
    surfaces[1].meta[1] = 1;
    surfaces[1].meta[2] = 0; // not a cursor cap -> window row
    surfaces[1].meta[3] = 0;

    const size_t totalCells = static_cast<size_t>(kBins) * 2;
    std::vector<GLuint> deposits(totalCells, 0u);
    std::vector<float> heights(totalCells * 2, 0.0f);
    for (size_t i = 0; i < totalCells; ++i) {
        heights[i * 2 + 0] = kSeedH;
        heights[i * 2 + 1] = kSeedH;
    }
    std::vector<float> visibility(totalCells, 1.0f);
    std::vector<float> backupHeights(totalCells * 2, 0.0f);
    std::vector<GLuint> backupDeposits(totalCells, 0u);

    constexpr GLenum kShaderStorageBuffer = 0x90D2;
    constexpr GLenum kDynamicDraw = 0x88E8;
    constexpr GLenum kTexture2d = 0x0DE1;
    constexpr GLenum kRg32f = 0x8230;
    constexpr GLenum kReadOnly = 0x88B8;
    constexpr GLenum kWriteOnly = 0x88B9;
    GLuint buffers[6] = {};
    gl.pGenBuffers(6, buffers);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[0]);
    gl.pBufferData(kShaderStorageBuffer, static_cast<GLsizeiptr>(sizeof(surfaces)), surfaces,
                   kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                   deposits.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                   heights.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                   visibility.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[4]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                   backupHeights.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[5]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                   backupDeposits.data(), kDynamicDraw);
    for (GLuint i = 0; i < 6; ++i) {
        gl.pBindBufferBase(kShaderStorageBuffer, 2 + i, buffers[i]);
    }
    GLuint heightTex = 0;
    gl.pGenTextures(1, &heightTex);
    gl.pBindTexture(kTexture2d, heightTex);
    gl.pTexStorage2D(kTexture2d, 1, kRg32f, kBins, 2);
    gl.pBindImageTexture(0, heightTex, 0, 0, 0, kWriteOnly, kRg32f);

    gl.pUseProgram(accumProgram);
    auto u = [&](const char *name) { return gl.pGetUniformLocation(accumProgram, name); };
    gl.pUniform1i(u("uSurfaceCount"), 2);
    gl.pUniform1i(u("uMaxBins"), kBins);
    gl.pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
    gl.pUniform1f(u("uDt"), 0.0f); // isolate the clamp: no drift/shove/blow-off
    gl.pUniform1f(u("uTime"), 0.0f);
    gl.pUniform1f(u("uTimeWindBase"), 0.0f);
    gl.pUniform1f(u("uWindStrength"), 0.0f);
    gl.pUniform1f(u("uMeltStep"), 0.0f);
    gl.pUniform1f(u("uWindowMeltScale"), SnowConfig{}.windowMeltScale);
    gl.pUniform1f(u("uGustFactor"), 0.0f);
    gl.pUniform1f(u("uAccumLimit"), kLimit);
    gl.pUniform1i(u("uCursorActive"), 0);
    gl.pUniform1f(u("uPlowRadius"), 0.0f);
    gl.pUniform1f(u("uCursorShoveForce"), 0.0f);
    gl.pUniform1i(u("uCursorShoveEnabled"), 0);
    gl.pUniform1ui(u("uAvalancheRowBits"), 0u);
    gl.pUniform1i(u("uForceStore"), 1);
    gl.pUniform1i(u("uExtraDepositCount"), 0);
    gl.pUniform1i(u("uExtraRowDepositCount"), 0);
    gl.pUniform1i(u("uWindowSlideEnabled"), 0);
    gl.pUniform1i(u("uSlideEventOffset"), -1);
    gl.pUniform1i(u("uPass"), 0);

    gl.pDispatchCompute(static_cast<GLuint>((kBins + 127) / 128), 2, 1);
    gl.pFinish();
    gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
    gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                         static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                         heights.data());
    gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
    gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                         static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                         deposits.data());
    gl.pBindBuffer(kShaderStorageBuffer, 0);
    const GLenum err = gl.pGetError();
    gl.pBindImageTexture(0, 0, 0, 0, 0, kReadOnly, kRg32f);
    gl.pDeleteTextures(1, &heightTex);
    gl.pDeleteBuffers(6, buffers);
    gl.pDeleteProgram(accumProgram);
    QVERIFY2(err == 0, qPrintable(QStringLiteral("Pass 0 dispatch GL error: %1").arg(err)));

    double bottomTotal = 0.0;
    float bottomMin = kSeedH;
    double windowTotal = 0.0;
    for (int b = 0; b < kBins; ++b) {
        const float bottomH = heights[static_cast<size_t>(b) * 2 + 1];
        bottomTotal += bottomH;
        bottomMin = std::min(bottomMin, bottomH);
        windowTotal += heights[(static_cast<size_t>(kBins) + static_cast<size_t>(b)) * 2 + 1];
    }
    QVERIFY2(bottomMin >= kSeedH - 1e-3f,
             qPrintable(QStringLiteral("Pass 0 clamped the bottom row: min=%1 (seed %2)")
                            .arg(bottomMin, 0, 'f', 3)
                            .arg(kSeedH, 0, 'f', 3)));
    QVERIFY2(std::abs(windowTotal - static_cast<double>(kBins) * kLimit) <= 1e-2,
             qPrintable(QStringLiteral("Window row did not clamp to the limit: total=%1")
                            .arg(windowTotal, 0, 'f', 4)));
    double depositsPx = 0.0;
    for (GLuint d : deposits) {
        depositsPx += static_cast<double>(d) * 0.001;
    }
    // Window over-limit excess (kBins * (kSeedH - kLimit) * 0.9) must survive in the
    // bottom heights + deposits, minus the documented 10% atmospheric loss.
    const double seedTotal = static_cast<double>(totalCells) * kSeedH;
    const double policyLoss = static_cast<double>(kBins) * (kSeedH - kLimit) * 0.1;
    const double combined = bottomTotal + windowTotal + depositsPx;
    QVERIFY2(combined >= seedTotal - policyLoss - 0.5,
             qPrintable(QStringLiteral("Pass 0 lost mass beyond the slide-off policy: "
                                       "combined=%1 expected>=%2")
                            .arg(combined, 0, 'f', 4)
                            .arg(seedTotal - policyLoss - 0.5, 0, 'f', 4)));
    qInfo().noquote() << QStringLiteral("pass0 bottom clamp: bottomTotal=%1 windowTotal=%2 "
                                        "depositsPx=%3 policyLoss=%4")
                             .arg(bottomTotal, 0, 'f', 3)
                             .arg(windowTotal, 0, 'f', 3)
                             .arg(depositsPx, 0, 'f', 3)
                             .arg(policyLoss, 0, 'f', 3);
}

void TestLinuxSnow::testComputeResamplePass2Conservation()
{
    // Pass 2 (window resample) must mirror CPU resampleHeights(): widening is scaled
    // back to the source total, and shrink loss is max(0, srcTotal - dstTotal) rather
    // than a tail sum (the retained endpoint must not be double-counted).
    OffscreenComputeGl gl;
    if (!gl.init()) {
        REQUIRE_COMPUTE_OR_SKIP(gl.requiredFailure());
    }
    QByteArray shaderError;
    const GLuint accumProgram =
        gl.compileCompute(resolveShaderPath("snow_accum.comp"), shaderError);
    QVERIFY2(accumProgram != 0, shaderError.constData());

    constexpr int kBins = 64;
    constexpr GLenum kShaderStorageBuffer = 0x90D2;
    constexpr GLenum kDynamicDraw = 0x88E8;
    constexpr GLenum kTexture2d = 0x0DE1;
    constexpr GLenum kRg32f = 0x8230;
    constexpr GLenum kReadOnly = 0x88B8;
    constexpr GLenum kWriteOnly = 0x88B9;

    GpuSurfaceRaw surfaces[2];
    surfaces[0].rect[0] = 0.0f;
    surfaces[0].rect[1] = 1040.0f;
    surfaces[0].rect[2] = 128.0f;
    surfaces[0].rect[3] = 1040.0f;
    surfaces[0].meta[0] = kBins;
    surfaces[0].meta[1] = 1;
    surfaces[0].meta[2] = 0;
    surfaces[0].meta[3] = 0;
    surfaces[1].rect[0] = 16.0f;
    surfaces[1].rect[1] = 300.0f;
    surfaces[1].rect[2] = 64.0f;
    surfaces[1].rect[3] = 300.0f;
    surfaces[1].meta[0] = 0;
    surfaces[1].meta[1] = 1;
    surfaces[1].meta[2] = 0;
    surfaces[1].meta[3] = 0;

    GLuint buffers[6] = {};
    gl.pGenBuffers(6, buffers);

    // Runs one pass-2 resample of row 1 (window) from prevBins -> newBins using the
    // supplied source heights (in px) and pending deposits (milli-px), returning the
    // resampled row heights and both rows' deposits.
    auto runResample = [&](int prevBins, int newBins, const std::vector<float> &srcHeights,
                           const std::vector<GLuint> &srcDeps, std::vector<float> &dstHeights,
                           std::vector<GLuint> &dstDeps) {
        surfaces[1].meta[0] = newBins;
        const size_t totalCells = static_cast<size_t>(kBins) * 2;
        std::vector<GLuint> deposits(totalCells, 0u);
        std::vector<float> heights(totalCells * 2, 0.0f);
        std::vector<float> visibility(totalCells, 1.0f);
        std::vector<float> backupHeights(totalCells * 2, 0.0f);
        std::vector<GLuint> backupDeposits(totalCells, 0u);
        for (int b = 0; b < prevBins; ++b) {
            const size_t cell = static_cast<size_t>(kBins) + static_cast<size_t>(b);
            backupHeights[cell * 2 + 0] = srcHeights[static_cast<size_t>(b)];
            backupDeposits[cell] = srcDeps[static_cast<size_t>(b)];
        }
        gl.pBindBuffer(kShaderStorageBuffer, buffers[0]);
        gl.pBufferData(kShaderStorageBuffer, static_cast<GLsizeiptr>(sizeof(surfaces)),
                       surfaces, kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                       deposits.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                       heights.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                       visibility.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[4]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(backupHeights.size() * sizeof(float)),
                       backupHeights.data(), kDynamicDraw);
        gl.pBindBuffer(kShaderStorageBuffer, buffers[5]);
        gl.pBufferData(kShaderStorageBuffer,
                       static_cast<GLsizeiptr>(backupDeposits.size() * sizeof(GLuint)),
                       backupDeposits.data(), kDynamicDraw);
        for (GLuint i = 0; i < 6; ++i) {
            gl.pBindBufferBase(kShaderStorageBuffer, 2 + i, buffers[i]);
        }
        GLuint heightTex = 0;
        gl.pGenTextures(1, &heightTex);
        gl.pBindTexture(kTexture2d, heightTex);
        gl.pTexStorage2D(kTexture2d, 1, kRg32f, kBins, 2);
        gl.pBindImageTexture(0, heightTex, 0, 0, 0, kWriteOnly, kRg32f);

        gl.pUseProgram(accumProgram);
        auto u = [&](const char *name) { return gl.pGetUniformLocation(accumProgram, name); };
        gl.pUniform1i(u("uSurfaceCount"), 2);
        gl.pUniform1i(u("uMaxBins"), kBins);
        gl.pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
        gl.pUniform1f(u("uDt"), 0.0f);
        gl.pUniform1f(u("uTime"), 0.0f);
        gl.pUniform1f(u("uTimeWindBase"), 0.0f);
        gl.pUniform1f(u("uWindStrength"), 0.0f);
        gl.pUniform1f(u("uMeltStep"), 0.0f);
        gl.pUniform1f(u("uWindowMeltScale"), SnowConfig{}.windowMeltScale);
        gl.pUniform1f(u("uGustFactor"), 0.0f);
        gl.pUniform1f(u("uAccumLimit"), 24.0f);
        gl.pUniform1i(u("uCursorActive"), 0);
        gl.pUniform1f(u("uPlowRadius"), 0.0f);
        gl.pUniform1f(u("uCursorShoveForce"), 0.0f);
        gl.pUniform1i(u("uCursorShoveEnabled"), 0);
        gl.pUniform1ui(u("uAvalancheRowBits"), 0u);
        gl.pUniform1i(u("uForceStore"), 1);
        gl.pUniform1i(u("uExtraDepositCount"), 0);
        gl.pUniform1i(u("uExtraRowDepositCount"), 0);
        gl.pUniform1i(u("uWindowSlideEnabled"), 0);
        gl.pUniform1i(u("uSlideEventOffset"), -1);
        gl.pUniform4i(u("uResampleInfo[0]"), 0, 0, 0, 0);
        gl.pUniform4i(u("uResampleInfo[1]"), 1, prevBins, newBins, 1);
        gl.pUniform1i(u("uPass"), 2);

        gl.pDispatchCompute(static_cast<GLuint>((kBins + 127) / 128), 2, 1);
        gl.pFinish();
        gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
        gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                             static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                             heights.data());
        gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
        gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                             static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                             deposits.data());
        gl.pBindBuffer(kShaderStorageBuffer, 0);
        gl.pBindImageTexture(0, 0, 0, 0, 0, kReadOnly, kRg32f);
        gl.pDeleteTextures(1, &heightTex);
        dstHeights.assign(newBins, 0.0f);
        for (int b = 0; b < newBins; ++b) {
            dstHeights[static_cast<size_t>(b)] =
                heights[(static_cast<size_t>(kBins) + static_cast<size_t>(b)) * 2 + 0];
        }
        dstDeps.assign(deposits.begin(), deposits.end());
    };

    // Case A: uniform widening 8 -> 16 bins. Endpoint interpolation would double the
    // row mass; the widening clamp must scale it back to the source total (2.0 px/bin).
    {
        const std::vector<float> src(8, 4.0f);
        const std::vector<GLuint> deps(8, 0u);
        std::vector<float> dst;
        std::vector<GLuint> dstDeps;
        runResample(8, 16, src, deps, dst, dstDeps);
        double dstTotal = 0.0;
        for (float h : dst) {
            dstTotal += h;
        }
        QVERIFY2(std::abs(dstTotal - 32.0) <= 0.02,
                 qPrintable(QStringLiteral("Widening created mass: dstTotal=%1 (src 32)")
                                .arg(dstTotal, 0, 'f', 4)));
        for (int b = 0; b < 16; ++b) {
            QVERIFY2(std::abs(dst[static_cast<size_t>(b)] - 2.0f) <= 0.01f,
                     qPrintable(QStringLiteral("Widening clamp produced uneven bins: bin%1=%2")
                                    .arg(b)
                                    .arg(dst[static_cast<size_t>(b)], 0, 'f', 4)));
        }
        for (GLuint d : dstDeps) {
            QCOMPARE(d, 0u);
        }
    }

    // Case B: [1,0,0,1] -> 2 bins keeps [1,1] with zero loss; the old tail-sum code
    // double-counted the retained endpoint and emitted a phantom 1.0 px clump/deposit.
    {
        const std::vector<float> src{1.0f, 0.0f, 0.0f, 1.0f};
        const std::vector<GLuint> deps{500u, 0u, 0u, 700u};
        std::vector<float> dst;
        std::vector<GLuint> dstDeps;
        runResample(4, 2, src, deps, dst, dstDeps);
        QVERIFY2(std::abs(dst[0] - 1.0f) <= 1e-4f && std::abs(dst[1] - 1.0f) <= 1e-4f,
                 qPrintable(QStringLiteral("Endpoint shrink resample mismatch: [%1, %2]")
                                .arg(dst[0], 0, 'f', 5)
                                .arg(dst[1], 0, 'f', 5)));
        QCOMPARE(dstDeps[static_cast<size_t>(kBins) + 0], 500u);
        QCOMPARE(dstDeps[static_cast<size_t>(kBins) + 1], 700u);
        for (int b = 0; b < kBins; ++b) {
            QCOMPARE(dstDeps[static_cast<size_t>(b)], 0u);
        }
    }

    // Case C: uniform shrink [4,4,4,4] -> 2 bins loses exactly srcTotal - dstTotal = 8 px;
    // with slide-off disabled it must land on the taskbar deposits at the mapped bin.
    {
        const std::vector<float> src(4, 4.0f);
        const std::vector<GLuint> deps(4, 0u);
        std::vector<float> dst;
        std::vector<GLuint> dstDeps;
        runResample(4, 2, src, deps, dst, dstDeps);
        QVERIFY2(std::abs(dst[0] - 4.0f) <= 1e-4f && std::abs(dst[1] - 4.0f) <= 1e-4f,
                 qPrintable(QStringLiteral("Uniform shrink resample mismatch: [%1, %2]")
                                .arg(dst[0], 0, 'f', 5)
                                .arg(dst[1], 0, 'f', 5)));
        // Window rect.x = 16; dstBin = 1 -> worldX = 16 + 1.5 * 2 = 19 -> bottom bin 9.
        QCOMPARE(dstDeps[9u], 8000u);
        double otherDeps = 0.0;
        for (int b = 0; b < kBins; ++b) {
            if (b != 9) {
                otherDeps += static_cast<double>(dstDeps[static_cast<size_t>(b)]);
            }
        }
        QCOMPARE(otherDeps, 0.0);
    }

    gl.pDeleteBuffers(6, buffers);
    gl.pDeleteProgram(accumProgram);
}

void TestLinuxSnow::testVanishedWindowFlushesParkedBuffers()
{
    // Parked slide-off mass must not vanish with a closed window: the slow-rebuild path
    // flushes unmatched previous surfaces' buckets as falling clumps (slide on) or
    // taskbar snow (slide off) instead of silently dropping them.
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.accumulationHeightLimit = 12.0f;
    cfg.windowPileHeightLimit = 0.0f; // windows inherit the scenario limit (v14 ships a 18 px default)

    SnowSimulation sim;
    sim.setSeed(1357u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    sim.applyConfig(cfg);
    WindowSurfaceInfo win;
    win.id = QStringLiteral("vanishing-window");
    win.rect = QRectF(300.0, 240.0, 900.0, 420.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    QCOMPARE(sim.surfaces()[1].kind, SurfaceKind::Window);
    const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
    const float limit = cfg.accumulationHeightLimit;
    std::vector<float> seeded(static_cast<size_t>(bins), 0.0f);
    for (int b = 12; b < bins - 12; ++b) {
        seeded[static_cast<size_t>(b)] = limit;
    }
    const int overBin = bins / 2;

    // Two sub-threshold injections park 0.8 px of overflow without spawning a clump.
    GlobalSleighState sleigh;
    for (int i = 0; i < 2; ++i) {
        seeded[static_cast<size_t>(overBin)] = limit + 0.4f;
        sim.syncGpuHeights(1, seeded.data(), bins);
        sim.step(1.0f / 30.0f, sleigh);
    }
    QVERIFY2(std::abs(sim.bufferedSlideMass() - 0.8) <= 1e-4,
             qPrintable(QStringLiteral("Parked mass before close: %1 (expected 0.8)")
                            .arg(sim.bufferedSlideMass(), 0, 'f', 5)));
    QVERIFY(sim.clumps().empty());

    // Close the window: the parked mass must fall out as a clump, not disappear.
    sim.setWindowsGlobal({});
    double clumpMass = 0.0;
    for (const SnowClump &c : sim.clumps()) {
        clumpMass += static_cast<double>(c.mass);
    }
    QVERIFY2(!sim.clumps().empty(), "Vanished window did not flush parked slide buffers");
    QVERIFY2(std::abs(clumpMass - 0.8) <= 2e-3,
             qPrintable(QStringLiteral("Flushed clump mass %1 differs from parked 0.8")
                            .arg(clumpMass, 0, 'f', 5)));
    QVERIFY2(sim.bufferedSlideMass() <= 1e-4,
             qPrintable(QStringLiteral("Parked buffers not cleared after flush: %1")
                            .arg(sim.bufferedSlideMass(), 0, 'f', 5)));
    qInfo().noquote() << QStringLiteral("vanished window flush: clumps=%1 mass=%2")
                             .arg(sim.clumps().size())
                             .arg(clumpMass, 0, 'f', 4);
}

void TestLinuxSnow::testDepositShareConservationCpu()
{
    struct PreSurf {
        SurfaceKind kind = SurfaceKind::Window;
        float localX = 0.0f;
        float localY = 0.0f;
        float width = 0.0f;
        std::vector<float> heights;
        std::vector<float> visibility;
    };
    auto captureSurfaces = [](const SnowSimulation &sim) {
        std::vector<PreSurf> out;
        out.reserve(sim.surfaces().size());
        for (const AccumSurface &s : sim.surfaces()) {
            out.push_back(PreSurf{s.kind, s.localX, s.localY, s.width, s.heights, s.visibility});
        }
        return out;
    };
    auto totalMass = [](const SnowSimulation &sim) {
        double total = 0.0;
        for (const AccumSurface &s : sim.surfaces()) {
            for (float h : s.heights) {
                total += static_cast<double>(h);
            }
        }
        for (const SnowClump &c : sim.clumps()) {
            total += static_cast<double>(c.mass);
        }
        total += static_cast<double>(sim.bufferedSlideMass());
        return total;
    };
    auto expectedStepGain = [](const std::vector<GpuParticleData> &beforePool,
                               int activeCount,
                               const std::vector<PreSurf> &pre,
                               const std::vector<GpuParticleData> &afterPool,
                               const SnowConfig &cfg,
                               double &skippedWindow,
                               double &skippedBottom) {
        double expected = 0.0;
        constexpr std::array<float, 5> kWeights = {0.10f, 0.22f, 0.36f, 0.22f, 0.10f};
        const int count = std::min<int>(
            activeCount,
            std::min<int>(static_cast<int>(beforePool.size()),
                          static_cast<int>(afterPool.size())));
        for (int i = 0; i < count; ++i) {
            const GpuParticleData &preP = beforePool[static_cast<size_t>(i)];
            const GpuParticleData &postP = afterPool[static_cast<size_t>(i)];
            const int layer = static_cast<int>(std::lround(preP.layer));
            if (layer <= 0) {
                continue;
            }
            // Respawned within the frame (resetParticleToTop writes a negative y).
            if (!(preP.y >= 0.0f && postP.y < 0.0f)) {
                continue;
            }
            const bool windowAccepts =
                cfg.windowSnowEnabled && layer < 32 &&
                ((SnowSimulation::kWindowDepositLayerMask >> static_cast<uint32_t>(layer)) & 1u) !=
                    0u;
            double matchedGain = 0.0;
            auto tryMatch = [&](const PreSurf &s) -> bool {
                if (s.kind == SurfaceKind::CursorCap) {
                    return false;
                }
                if (s.kind == SurfaceKind::Window && !windowAccepts) {
                    return false;
                }
                if (preP.x < s.localX || preP.x >= s.localX + s.width) {
                    return false;
                }
                const int bins = static_cast<int>(s.heights.size());
                if (bins <= 0) {
                    return false;
                }
                const int bin = std::clamp(
                    static_cast<int>((preP.x - s.localX) /
                                     static_cast<float>(SnowSimulation::kBinWidthPx)),
                    0, bins - 1);
                if (bin < static_cast<int>(s.visibility.size()) &&
                    s.visibility[static_cast<size_t>(bin)] < 0.5f) {
                    return false;
                }
                const float top = s.localY - s.heights[static_cast<size_t>(bin)];
                if (preP.y > top + 3.0f) {
                    return false;
                }
                const float roleBoost =
                    (s.kind == SurfaceKind::Window)
                        ? (SnowSimulation::kBaseWindowDepositBoost * cfg.windowSnowBoost)
                        : 1.0f;
                // tryDepositFlake now always routes the gain through depositToSurface
                // (saturated bins spread to neighbors/overflow instead of discarding the
                // flake), so the model no longer zeroes matchedGain at the limit.
                matchedGain = (1.00 + 0.75 * preP.depth) * roleBoost;
                const int kernelOffsets[5] = {-2, -1, 0, 1, 2};
                double skipped = 0.0;
                for (int k = 0; k < 5; ++k) {
                    const int nb = bin + kernelOffsets[k];
                    const bool visible =
                        nb >= 0 && nb < bins &&
                        (static_cast<size_t>(nb) >= s.visibility.size() ||
                         s.visibility[static_cast<size_t>(nb)] >= 0.5f);
                    if (!visible) {
                        skipped += matchedGain * static_cast<double>(kWeights[static_cast<size_t>(k)]);
                    }
                }
                if (s.kind == SurfaceKind::Window) {
                    skippedWindow += skipped;
                } else {
                    skippedBottom += skipped;
                }
                return true;
            };
            bool matched = false;
            if (!windowAccepts) {
                if (!pre.empty()) {
                    matched = tryMatch(pre[0]);
                }
            } else {
                for (int si = static_cast<int>(pre.size()) - 1; si >= 1 && !matched; --si) {
                    matched = tryMatch(pre[static_cast<size_t>(si)]);
                }
                if (!matched && !pre.empty()) {
                    matched = tryMatch(pre[0]);
                }
            }
            if (matched) {
                expected += matchedGain;
            }
        }
        return expected;
    };

    // Part A: overlapping windows leave only a 4-bin visible strip on the lower window, so every
    // deposit there has occluded/out-of-bounds 5-bin kernel shares. Small-window outer bins on the
    // upper windows are out-of-bounds too. With slide-off enabled, skipped window shares must land
    // in the slide buffers/clumps instead of vanishing.
    {
        SnowConfig cfg;
        cfg.flakeDensity = 4000;
        cfg.fallSpeed = 2.0f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = false;
        cfg.windowSlideEnabled = true;
        cfg.windowSlideScale = 1.0f;
        cfg.accumulationHeightLimit = 24.0f;

        SnowSimulation sim;
        sim.setSeed(2024u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(cfg);
        WindowSurfaceInfo lower;
        lower.id = QStringLiteral("occluded-lower");
        lower.rect = QRectF(300.0, 400.0, 32.0, 300.0);
        lower.stackingOrder = 1;
        WindowSurfaceInfo upper;
        upper.id = QStringLiteral("occluder-upper");
        upper.rect = QRectF(300.0, 200.0, 24.0, 400.0);
        upper.stackingOrder = 2;
        sim.setWindowsGlobal({lower, upper});
        QVERIFY(sim.surfaces().size() == 3);
        const AccumSurface &lowerSurf = sim.surfaces()[1];
        QCOMPARE(lowerSurf.visibility.front(), 0.0f);
        QCOMPARE(lowerSurf.visibility.back(), 1.0f);
        sim.clearAccumulation();

        const int activeCount = sim.activeParticleCount();
        std::vector<GpuParticleData> poolCurrent = sim.exportGpuParticlePool();
        GlobalSleighState sleigh;
        constexpr float kDt = 1.0f / 60.0f;
        constexpr int kFrames = 600;
        double expectedGain = 0.0;
        double skippedWindow = 0.0;
        double skippedBottom = 0.0;
        double actualDelta = 0.0;
        double maxParked = 0.0;
        for (int f = 0; f < kFrames; ++f) {
            const std::vector<PreSurf> pre = captureSurfaces(sim);
            const double beforeTotal = totalMass(sim);
            sim.step(kDt, sleigh);
            std::vector<GpuParticleData> poolNext = sim.exportGpuParticlePool();
            const double afterTotal = totalMass(sim);
            expectedGain += expectedStepGain(poolCurrent, activeCount, pre, poolNext, cfg,
                                             skippedWindow, skippedBottom);
            actualDelta += afterTotal - beforeTotal;
            poolCurrent.swap(poolNext);
            double parked = static_cast<double>(sim.bufferedSlideMass());
            for (const SnowClump &c : sim.clumps()) {
                parked += static_cast<double>(c.mass);
            }
            maxParked = std::max(maxParked, parked);
        }
        const double tolerance = std::max(0.05, expectedGain * 1e-4);
        QVERIFY2(skippedWindow > 0.5,
                 qPrintable(QStringLiteral("Scenario did not deposit on occluded/boundary window "
                                           "bins: skippedWindow=%1")
                                .arg(skippedWindow, 0, 'f', 4)));
        QVERIFY2(maxParked > 0.05,
                 qPrintable(QStringLiteral("Skipped window shares were not parked in slide "
                                           "buffers/clumps: maxParked=%1")
                                .arg(maxParked, 0, 'f', 4)));
        QVERIFY2(std::abs(actualDelta - expectedGain) <= tolerance,
                 qPrintable(QStringLiteral("Window deposit shares lost mass: expectedGain=%1 "
                                           "actualDelta=%2 diff=%3 skippedWindow=%4 "
                                           "skippedBottom=%5")
                                .arg(expectedGain, 0, 'f', 5)
                                .arg(actualDelta, 0, 'f', 5)
                                .arg(actualDelta - expectedGain, 0, 'f', 5)
                                .arg(skippedWindow, 0, 'f', 5)
                                .arg(skippedBottom, 0, 'f', 5)));
        qInfo().noquote() << QStringLiteral("CPU window share conservation: expected=%1 actual=%2 "
                                             "skippedWindow=%3 skippedBottom=%4 maxParked=%5 "
                                             "bufferedEnd=%6 clumpsEnd=%7")
                                 .arg(expectedGain, 0, 'f', 4)
                                 .arg(actualDelta, 0, 'f', 4)
                                 .arg(skippedWindow, 0, 'f', 4)
                                 .arg(skippedBottom, 0, 'f', 4)
                                 .arg(maxParked, 0, 'f', 4)
                                 .arg(sim.bufferedSlideMass(), 0, 'f', 4)
                                 .arg(sim.clumps().size());
    }

    // Part B: bottom-row renormalization near bin 0. A window at x=1 with snow only in bin 0 is
    // shaken vertically (slide-off disabled) to spawn bottom-depositing sparkles at x in [1, 3),
    // i.e. bottom bins 0..1 whose 5-bin kernel has out-of-bounds shares. Each sparkle has an exact
    // gain of 0.45 + 5*0.12 = 1.05 px. The taskbar is raised to localY=880 so the sparkles spawn
    // just above the seeded bottom row and collide immediately after one ordinary frame.
    {
        constexpr float kSparkleBinH = 5.0f;
        SnowConfig cfg;
        cfg.flakeDensity = 200;
        cfg.fallSpeed = 0.2f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = true;
        cfg.windowSlideEnabled = false;
        cfg.taskbarOffset = 200; // bottom surface localY == 880
        cfg.accumulationHeightLimit = 24.0f;

        SnowSimulation sim;
        sim.setSeed(2468u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(cfg);
        WindowSurfaceInfo win;
        win.id = QStringLiteral("edge-sparkle-window");
        win.rect = QRectF(1.0, 760.0, 400.0, 100.0);
        win.stackingOrder = 1;
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
        QVERIFY(sim.surfaces().size() >= 2);
        QCOMPARE(sim.surfaces()[0].localY, 880.0f);
        const int windowBins = static_cast<int>(sim.surfaces()[1].heights.size());
        QVERIFY(windowBins >= 2);
        std::vector<float> seed(static_cast<size_t>(windowBins), 0.0f);
        seed[0] = kSparkleBinH;
        sim.syncGpuHeights(1, seed.data(), windowBins);
        QVERIFY(sim.surfaces()[1].hasSnow);

        // Rapid vertical reversals build shake energy without horizontal drag-shedding; the
        // trigger lands at localY=870 with the window still at localX=1.
        bool triggered = false;
        double y = 760.0;
        for (int i = 0; i < 10 && !triggered; ++i) {
            const double nextY = (i % 2 == 0) ? 870.0 : 760.0;
            const double dy = nextY - y;
            y = nextY;
            win.rect = QRectF(1.0, y, 400.0, 100.0);
            win.delta = QPointF(0.0, dy);
            win.hasPrevious = true;
            sim.setWindowsGlobal({win});
            if (!sim.surfaces()[1].hasSnow) {
                triggered = true;
            }
        }
        QVERIFY2(triggered, "Vertical shake should trigger the CPU avalanche");
        QCOMPARE(sim.surfaces()[1].localY, 870.0f);
        for (float h : sim.surfaces()[1].heights) {
            QCOMPARE(h, 0.0f);
        }
        QVERIFY(sim.clumps().empty());
        QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

        // Stop ambient flakes from landing on the window; keep the spawned sparkles.
        cfg.windowSnowEnabled = false;
        sim.applyConfig(cfg);

        auto rowTotal = [](const AccumSurface &surf) {
            double sum = 0.0;
            for (float h : surf.heights) {
                sum += static_cast<double>(h);
            }
            return sum;
        };
        const int activeCount = sim.activeParticleCount();
        std::vector<GpuParticleData> poolCurrent = sim.exportGpuParticlePool();
        GlobalSleighState sleigh;
        // Tiny step to read the sparkle count before any can collide with the bottom row.
        sim.step(1e-4f, sleigh);
        std::vector<GpuParticleData> poolAfterTiny = sim.exportGpuParticlePool();
        poolCurrent.swap(poolAfterTiny);
        const int sparkleCountInitial =
            static_cast<int>(sim.instances().size()) - sim.activeParticleCount();
        QVERIFY2(sparkleCountInitial > 0,
                 "Expected avalanche to spawn bottom-depositing sparkles");
        QCOMPARE(static_cast<int>(sim.surfaces()[1].heights.size()), windowBins);

        // Seed bottom bins 0..2 at 15 px -> topY=865, just below the sparkle spawn band
        // (865..870), so every sparkle collides on the next regular frame without drifting off
        // the boundary bins.
        const int bottomBins = static_cast<int>(sim.surfaces()[0].heights.size());
        QVERIFY(bottomBins >= 4);
        std::vector<float> bottomSeed(static_cast<size_t>(bottomBins), 0.0f);
        for (int b = 0; b < 3; ++b) {
            bottomSeed[static_cast<size_t>(b)] = 15.0f;
        }
        sim.syncGpuHeights(0, bottomSeed.data(), bottomBins);
        const double baselineTotal = totalMass(sim);
        const double bottomSeedMass = 45.0;

        constexpr float kDt = 1.0f / 60.0f;
        constexpr int kMaxFrames = 360;
        double expectedAmbient = 0.0;
        double skippedWindow = 0.0;
        double skippedBottom = 0.0;
        double actualDelta = 0.0;
        int framesRun = 0;
        for (int f = 0; f < kMaxFrames; ++f) {
            const std::vector<PreSurf> pre = captureSurfaces(sim);
            const double beforeTotal = totalMass(sim);
            sim.step(kDt, sleigh);
            std::vector<GpuParticleData> poolNext = sim.exportGpuParticlePool();
            const double afterTotal = totalMass(sim);
            expectedAmbient += expectedStepGain(poolCurrent, activeCount, pre, poolNext, cfg,
                                                skippedWindow, skippedBottom);
            actualDelta += afterTotal - beforeTotal;
            poolCurrent.swap(poolNext);
            framesRun = f + 1;
            const int sparklesNow =
                static_cast<int>(sim.instances().size()) - sim.activeParticleCount();
            if (sparklesNow == 0) {
                break;
            }
        }
        QVERIFY2(static_cast<int>(sim.instances().size()) - sim.activeParticleCount() == 0,
                 "Avalanche sparkles did not all land within the frame budget");
        QVERIFY2(framesRun < kMaxFrames, "Sparkles were not consumed before max frame budget");
        QVERIFY2(std::abs(baselineTotal - bottomSeedMass) <= 1.0,
                 "Expected the tiny pre-step to contribute negligible ambient mass");
        const double sparkleGain = 0.45 + static_cast<double>(kSparkleBinH) * 0.12;
        const double expectedTotal =
            expectedAmbient + static_cast<double>(sparkleCountInitial) * sparkleGain;
        const double finalTotal = totalMass(sim);
        actualDelta = finalTotal - baselineTotal;
        const double tolerance = std::max(0.02, expectedTotal * 1e-4);
        QVERIFY2(std::abs(actualDelta - expectedTotal) <= tolerance,
                 qPrintable(QStringLiteral("Bottom-row boundary deposit lost mass: expected=%1 "
                                           "actual=%2 diff=%3 sparkles=%4 sparkleGain=%5 "
                                           "skippedBottom=%6")
                                .arg(expectedTotal, 0, 'f', 5)
                                .arg(actualDelta, 0, 'f', 5)
                                .arg(actualDelta - expectedTotal, 0, 'f', 5)
                                .arg(sparkleCountInitial)
                                .arg(sparkleGain, 0, 'f', 3)
                                .arg(skippedBottom, 0, 'f', 4)));
        QVERIFY2(sim.clumps().empty(), "Bottom-row sparkle deposit should not spawn clumps");
        QVERIFY2(sim.bufferedSlideMass() == 0.0f, "Slide buffers should stay empty");
        qInfo().noquote() << QStringLiteral("CPU bottom-row renormalization: sparkles=%1 "
                                             "sparkleGain=%2 expected=%3 actual=%4 frames=%5 "
                                             "bottomTotal=%6 ambient=%7")
                                 .arg(sparkleCountInitial)
                                 .arg(sparkleGain, 0, 'f', 3)
                                 .arg(expectedTotal, 0, 'f', 4)
                                 .arg(actualDelta, 0, 'f', 4)
                                 .arg(framesRun)
                                 .arg(rowTotal(sim.surfaces()[0]), 0, 'f', 4)
                                 .arg(expectedAmbient, 0, 'f', 4);
    }
}

void TestLinuxSnow::testComputeOccludedWindowDepositParity()
{
    OffscreenComputeGl gl;
    if (!gl.init()) {
        REQUIRE_COMPUTE_OR_SKIP(gl.requiredFailure());
    }
    QByteArray shaderError;
    const GLuint simProgram =
        gl.compileCompute(resolveShaderPath("snow_sim.comp"), shaderError);
    QVERIFY2(simProgram != 0, shaderError.constData());

    SnowConfig cfg;
    cfg.flakeDensity = 4000;
    cfg.fallSpeed = 3.0f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.accumulationHeightLimit = 24.0f;

    SnowSimulation cpuSim;
    cpuSim.setSeed(2024u);
    cpuSim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    cpuSim.applyConfig(cfg);
    WindowSurfaceInfo lower;
    lower.id = QStringLiteral("gpu-occluded-lower");
    lower.rect = QRectF(300.0, 400.0, 640.0, 300.0);
    lower.stackingOrder = 1;
    WindowSurfaceInfo upper;
    upper.id = QStringLiteral("gpu-occluder-upper");
    upper.rect = QRectF(300.0, 200.0, 632.0, 400.0);
    upper.stackingOrder = 2;
    cpuSim.setWindowsGlobal({lower, upper});
    QVERIFY(cpuSim.surfaces().size() == 3);
    const AccumSurface &lowerSurf = cpuSim.surfaces()[1];
    QCOMPARE(lowerSurf.visibility[315], 0.0f);
    QCOMPARE(lowerSurf.visibility[316], 1.0f);
    QCOMPARE(lowerSurf.visibility.back(), 1.0f);
    cpuSim.clearAccumulation();

    struct SurfSnap {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float prevY = 0.0f;
        int bins = 0;
        int cursor = 0;
        std::vector<float> heights;
        std::vector<float> visibility;
    };
    std::vector<SurfSnap> surfSnaps;
    for (const AccumSurface &s : cpuSim.surfaces()) {
        SurfSnap snap;
        snap.x = s.localX;
        snap.y = s.localY;
        snap.w = s.width;
        snap.prevY = s.prevLocalY;
        snap.bins = static_cast<int>(s.heights.size());
        snap.cursor = (s.kind == SurfaceKind::CursorCap) ? 1 : 0;
        snap.heights = s.heights;
        snap.visibility = s.visibility;
        surfSnaps.push_back(std::move(snap));
    }
    QVERIFY(surfSnaps.size() >= 3);
    const std::vector<GpuParticleData> initialPool = cpuSim.exportGpuParticlePool();
    const int activeCount = std::clamp(
        cpuSim.activeParticleCount(), 0, static_cast<int>(initialPool.size()));
    QVERIFY(activeCount > 0);
    const int maxBins = cpuSim.maxBins();
    constexpr float kDt = 1.0f / 60.0f;
    constexpr int kSteps = 120;
    GlobalSleighState sleigh;
    std::vector<float> stepTimes;
    stepTimes.reserve(kSteps);
    double maxCpuParked = 0.0;
    for (int stepIdx = 0; stepIdx < kSteps; ++stepIdx) {
        cpuSim.step(kDt, sleigh);
        stepTimes.push_back(cpuSim.shaderTime());
        double parked = static_cast<double>(cpuSim.bufferedSlideMass());
        for (const SnowClump &c : cpuSim.clumps()) {
            parked += static_cast<double>(c.mass);
        }
        maxCpuParked = std::max(maxCpuParked, parked);
    }
    double cpuTotal = 0.0;
    for (const AccumSurface &s : cpuSim.surfaces()) {
        for (float h : s.heights) {
            cpuTotal += static_cast<double>(h);
        }
    }
    for (const SnowClump &c : cpuSim.clumps()) {
        cpuTotal += static_cast<double>(c.mass);
    }
    cpuTotal += static_cast<double>(cpuSim.bufferedSlideMass());
    QVERIFY2(cpuTotal > 1.0, "Expected CPU deposits on occluded-window scenario");

    const int rows = static_cast<int>(surfSnaps.size());
    const size_t totalCells = static_cast<size_t>(rows) * static_cast<size_t>(maxBins);
    const size_t tailOffset = totalCells;
    const size_t depositWords = totalCells + SnowSimulation::kSlideEventTailWords;
    std::vector<GpuParticleRaw> particles(static_cast<size_t>(activeCount));
    for (int i = 0; i < activeCount; ++i) {
        const GpuParticleData &p = initialPool[static_cast<size_t>(i)];
        GpuParticleRaw r{};
        r.posVel[0] = p.x;
        r.posVel[1] = p.y;
        r.posVel[2] = p.vx;
        r.posVel[3] = p.vy;
        r.phys[0] = p.baseSpeed;
        r.phys[1] = p.size;
        r.phys[2] = p.rotation;
        r.phys[3] = p.rotSpeed;
        r.style[0] = p.alpha;
        r.style[1] = p.softness;
        r.style[2] = p.phase;
        r.style[3] = p.flutterFreq;
        r.extra[0] = p.flutterAmp;
        r.extra[1] = p.depth;
        r.extra[2] = p.layer;
        r.extra[3] = p.spriteIndex;
        particles[static_cast<size_t>(i)] = r;
    }
    std::vector<SnowInstanceRaw> instances(particles.size());
    std::vector<GpuSurfaceRaw> gsurfs(static_cast<size_t>(rows));
    for (int row = 0; row < rows; ++row) {
        const SurfSnap &s = surfSnaps[static_cast<size_t>(row)];
        gsurfs[static_cast<size_t>(row)].rect[0] = s.x;
        gsurfs[static_cast<size_t>(row)].rect[1] = s.y;
        gsurfs[static_cast<size_t>(row)].rect[2] = s.w;
        gsurfs[static_cast<size_t>(row)].rect[3] = s.prevY;
        gsurfs[static_cast<size_t>(row)].meta[0] = s.bins;
        gsurfs[static_cast<size_t>(row)].meta[1] = 1;
        gsurfs[static_cast<size_t>(row)].meta[2] = s.cursor;
        gsurfs[static_cast<size_t>(row)].meta[3] = 0;
    }
    std::vector<GLuint> deposits(depositWords, 0u);
    std::vector<float> heights(totalCells * 2, 0.0f);
    std::vector<float> visibility(totalCells, 0.0f);
    for (int row = 0; row < rows; ++row) {
        const SurfSnap &s = surfSnaps[static_cast<size_t>(row)];
        const int bins = std::min<int>(maxBins, s.bins);
        for (int b = 0; b < bins; ++b) {
            const size_t idx = static_cast<size_t>(row) * static_cast<size_t>(maxBins) +
                               static_cast<size_t>(b);
            heights[idx * 2 + 0] = s.heights[static_cast<size_t>(b)];
            visibility[idx] = (static_cast<size_t>(b) < s.visibility.size())
                                  ? s.visibility[static_cast<size_t>(b)]
                                  : 0.0f;
        }
    }

    constexpr GLenum kShaderStorageBuffer = 0x90D2;
    constexpr GLbitfield kShaderStorageBarrierBit = 0x00002000;
    constexpr GLenum kDynamicCopy = 0x88EA;
    constexpr GLenum kDynamicDraw = 0x88E8;
    GLuint buffers[6] = {};
    gl.pGenBuffers(6, buffers);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[0]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(particles.size() * sizeof(GpuParticleRaw)),
                   particles.data(), kDynamicCopy);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[1]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(instances.size() * sizeof(SnowInstanceRaw)),
                   instances.data(), kDynamicCopy);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[2]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(gsurfs.size() * sizeof(GpuSurfaceRaw)),
                   gsurfs.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                   deposits.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[4]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                   heights.data(), kDynamicDraw);
    gl.pBindBuffer(kShaderStorageBuffer, buffers[5]);
    gl.pBufferData(kShaderStorageBuffer,
                   static_cast<GLsizeiptr>(visibility.size() * sizeof(float)),
                   visibility.data(), kDynamicDraw);
    for (GLuint i = 0; i < 6; ++i) {
        gl.pBindBufferBase(kShaderStorageBuffer, i, buffers[i]);
    }

    gl.pUseProgram(simProgram);
    auto u = [&](const char *name) { return gl.pGetUniformLocation(simProgram, name); };
    gl.pUniform1ui(u("uParticleCount"), static_cast<GLuint>(activeCount));
    gl.pUniform1f(u("uDt"), kDt);
    gl.pUniform2f(u("uScreenSize"), 1920.0f, 1080.0f);
    gl.pUniform1i(u("uSurfaceCount"), rows);
    gl.pUniform1i(u("uMaxBins"), maxBins);
    gl.pUniform1f(u("uBinWidth"), static_cast<float>(SnowSimulation::kBinWidthPx));
    gl.pUniform1f(u("uFallSpeed"), cfg.fallSpeed);
    gl.pUniform1f(u("uFlakeScale"), cfg.flakeScale);
    gl.pUniform1f(u("uWindStrength"), 0.0f);
    gl.pUniform1f(u("uAccumScale"), 1.0f);
    gl.pUniform1f(u("uTimeWindBase"), 0.0f);
    gl.pUniform1f(u("uParallaxFactor"), cfg.parallaxDepth);
    gl.pUniform1f(u("uRelaxFactor"),
                  std::clamp(1.0f - std::exp(-3.4f * kDt), 0.0f, 0.24f));
    gl.pUniform1f(u("uAccumLimit"), cfg.accumulationHeightLimit);
    gl.pUniform1i(u("uWindowSnowEnabled"), 1);
    gl.pUniform1ui(u("uWindowDepositLayerMask"),
                   static_cast<GLuint>(SnowSimulation::kWindowDepositLayerMask));
    gl.pUniform1f(u("uWindowDepositBoost"),
                  SnowSimulation::kBaseWindowDepositBoost * cfg.windowSnowBoost);
    gl.pUniform1i(u("uWindowSlideEnabled"), 1);
    gl.pUniform1i(u("uSlideEventOffset"), static_cast<GLint>(tailOffset));
    gl.pUniform1i(u("uCursorActive"), 0);
    gl.pUniform2f(u("uCursorPos"), 0.0f, 0.0f);
    gl.pUniform2f(u("uCursorVel"), 0.0f, 0.0f);
    gl.pUniform1f(u("uRepulsionRadius"), cfg.mouseRepulsionRadius);
    gl.pUniform1f(u("uRepulsionForce"), 0.0f);

    const GLuint groups = static_cast<GLuint>((activeCount + 127) / 128);
    for (int stepIdx = 0; stepIdx < kSteps; ++stepIdx) {
        gl.pUniform1f(u("uTime"), stepTimes[static_cast<size_t>(stepIdx)]);
        gl.pUniform1ui(u("uFrameSeed"), static_cast<GLuint>(1 + stepIdx));
        gl.pDispatchCompute(groups, 1, 1);
        if (stepIdx + 1 < kSteps) {
            gl.pMemoryBarrier(kShaderStorageBarrierBit);
        }
    }
    gl.pFinish();
    gl.pBindBuffer(kShaderStorageBuffer, buffers[3]);
    gl.pGetBufferSubData(kShaderStorageBuffer, 0,
                         static_cast<GLsizeiptr>(deposits.size() * sizeof(GLuint)),
                         deposits.data());
    gl.pBindBuffer(kShaderStorageBuffer, 0);
    const GLenum err = gl.pGetError();
    gl.pDeleteBuffers(6, buffers);
    gl.pDeleteProgram(simProgram);

    double gpuCellMass = 0.0;
    for (size_t i = 0; i < totalCells; ++i) {
        gpuCellMass += static_cast<double>(deposits[i]) * 0.001;
    }
    const uint32_t* tail = deposits.data() + tailOffset;
    const uint32_t tailCount =
        std::min<uint32_t>(tail[0], static_cast<uint32_t>(SnowSimulation::kMaxSnowClumps));
    double tailMass = 0.0;
    for (uint32_t i = 0; i < tailCount; ++i) {
        const size_t base = 1 + static_cast<size_t>(i) * 3;
        tailMass += static_cast<double>(tail[base + 2]) * 0.001;
    }
    tailMass += static_cast<double>(tail[1 + SnowSimulation::kMaxSnowClumps * 3]) * 0.001;
    const double gpuTotal = gpuCellMass + tailMass;

    QVERIFY2(err == 0, qPrintable(QStringLiteral("Occluded-window compute dispatch GL error: %1").arg(err)));
    QVERIFY2(tailMass > 0.05,
             qPrintable(QStringLiteral("GPU did not route skipped occluded/out-of-bounds window "
                                       "shares into slide events: tailMass=%1")
                            .arg(tailMass, 0, 'f', 5)));
    QVERIFY2(maxCpuParked > 0.05,
             qPrintable(QStringLiteral("CPU did not park/clump skipped window shares: maxParked=%1")
                            .arg(maxCpuParked, 0, 'f', 5)));
    const double relDiff = std::abs(gpuTotal - cpuTotal) /
                           std::max(1.0, 0.5 * (gpuTotal + cpuTotal));
    QVERIFY2(relDiff <= 0.05,
             qPrintable(QStringLiteral("Occluded window deposit parity mismatch: cpu=%1 gpu=%2 "
                                       "cell=%3 tail=%4 relDiff=%5%%")
                            .arg(cpuTotal, 0, 'f', 4)
                            .arg(gpuTotal, 0, 'f', 4)
                            .arg(gpuCellMass, 0, 'f', 4)
                            .arg(tailMass, 0, 'f', 4)
                            .arg(relDiff * 100.0, 0, 'f', 3)));
    qInfo().noquote() << QStringLiteral("GPU occluded window deposit parity: cpu=%1 gpu=%2 "
                                         "cells=%3 tail=%4 events=%5 maxCpuParked=%6 "
                                         "relDiffPct=%7")
                             .arg(cpuTotal, 0, 'f', 4)
                             .arg(gpuTotal, 0, 'f', 4)
                             .arg(gpuCellMass, 0, 'f', 4)
                             .arg(tailMass, 0, 'f', 4)
                             .arg(tailCount)
                             .arg(maxCpuParked, 0, 'f', 4)
                             .arg(relDiff * 100.0, 0, 'f', 3);
}

void TestLinuxSnow::testGpuDepositRowFidelityAcrossQueueOverflow()
{
    SnowSimulation sim;
    sim.setSeed(4321u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);
    sim.setComputeMode(true);

    QVector<WindowSurfaceInfo> windows;
    for (int i = 0; i < 5; ++i) {
        WindowSurfaceInfo w;
        w.id = QStringLiteral("deposit-row-win-%1").arg(i);
        w.rect = QRectF(50.0 + static_cast<qreal>(i) * 340.0, 200.0, 300.0, 200.0);
        w.stackingOrder = i + 1;
        windows.push_back(w);
    }
    sim.setWindowsGlobal(windows);
    sim.clearAccumulation();
    QVERIFY(sim.surfaces().size() >= 6);
    QCOMPARE(sim.surfaces()[0].kind, SurfaceKind::Bottom);
    for (int row = 1; row <= 5; ++row) {
        QCOMPARE(sim.surfaces()[static_cast<size_t>(row)].kind, SurfaceKind::Window);
        QVERIFY(sim.surfaces()[static_cast<size_t>(row)].heights.size() >= 100);
    }
    QCOMPARE(sim.bufferedSlideMass(), 0.0f);
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

    // Fill all 32 pending-deposit slots with entries across surface rows 1..4 (8 distinct bins
    // per row). Each deposit is 0.5 px -> 500 fixed units.
    constexpr size_t kQueueSlots = SnowSimulation::kMaxPendingGpuDeposits;
    QCOMPARE(kQueueSlots, size_t(32));
    for (int row = 1; row <= 4; ++row) {
        for (int j = 0; j < 8; ++j) {
            sim.enqueueGpuDeposit(10 + j * 10, 0.5f, row);
        }
    }

    // While the queue is full, enqueue a deposit for window row 5, which has no queued entry.
    // With slide-off enabled this must park in row 5's slide buckets rather than coalescing into
    // another row's entry. 0.25 px stays below the 3.58 spawn threshold.
    QCOMPARE(sim.surfaces()[5].heights.size(), size_t(150));
    sim.enqueueGpuDeposit(20, 0.25f, 5);
    auto rowBucketMass = [&](int row) {
        double sum = 0.0;
        const AccumSurface &surf = sim.surfaces()[static_cast<size_t>(row)];
        for (const SlideOverflowBucket &bucket : surf.slideBuckets) {
            sum += static_cast<double>(bucket.mass);
        }
        sum += static_cast<double>(surf.leftSpillAccum) +
               static_cast<double>(surf.rightSpillAccum);
        return sum;
    };
    QVERIFY2(std::abs(rowBucketMass(5) - 0.25) <= 1e-5,
             qPrintable(QStringLiteral("New-row window deposit did not park on row 5: row5=%1 "
                                       "buffered=%2")
                            .arg(rowBucketMass(5), 0, 'f', 5)
                            .arg(sim.bufferedSlideMass(), 0, 'f', 5)));
    for (int row = 1; row <= 4; ++row) {
        QVERIFY2(std::abs(rowBucketMass(row)) <= 1e-6,
                 "New-row window deposit leaked into another window row's slide buckets");
    }
    QVERIFY2(std::abs(sim.bufferedSlideMass() - 0.25f) <= 1e-5f,
             "Buffered slide mass should only contain row 5's 0.25 px deposit");
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);

    // While still full, enqueue a bottom-row (row 0) deposit, which has no queued entry either.
    // Bottom rows have no slide-off path, so the mass must ride the bounded per-row carry.
    sim.enqueueGpuDeposit(7, 0.75f, 0);
    QVERIFY2(std::abs(sim.bufferedSlideMass() - 0.25f) <= 1e-5f,
             "Bottom-row overflow must not be parked into a window's slide buckets");

    // First consume returns the original 32 entries unchanged; the bottom-row carry cannot fit
    // into the full uniform queue and must not be merged into any other row's slot.
    const std::vector<PendingGpuDeposit> firstBatch = sim.consumePendingGpuDeposits();
    QCOMPARE(firstBatch.size(), kQueueSlots);
    std::array<int, 6> countByRow{};
    std::array<uint32_t, 6> fixedByRow{};
    std::vector<std::vector<bool>> seenBin(6, std::vector<bool>(100, false));
    for (const PendingGpuDeposit &entry : firstBatch) {
        QVERIFY(entry.row >= 1 && entry.row <= 4);
        QCOMPARE(entry.fixedAmount, uint32_t(500));
        QVERIFY(entry.bin >= 10 && entry.bin <= 80 && ((entry.bin - 10) % 10) == 0);
        QVERIFY2(!seenBin[static_cast<size_t>(entry.row)][static_cast<size_t>(entry.bin)],
                 "Duplicate per-row bin in pending queue output");
        seenBin[static_cast<size_t>(entry.row)][static_cast<size_t>(entry.bin)] = true;
        ++countByRow[static_cast<size_t>(entry.row)];
        fixedByRow[static_cast<size_t>(entry.row)] += entry.fixedAmount;
    }
    for (int row = 1; row <= 4; ++row) {
        QCOMPARE(countByRow[static_cast<size_t>(row)], 8);
        QCOMPARE(fixedByRow[static_cast<size_t>(row)], uint32_t(8 * 500));
    }
    QCOMPARE(countByRow[0], 0);
    QCOMPARE(countByRow[5], 0);
    QVERIFY2(std::abs(rowBucketMass(5) - 0.25) <= 1e-5,
             "Consuming queued rows must not disturb row 5's parked slide mass");

    // Second consume drains the bounded carry under its own row 0/bin 7 with full mass intact.
    const std::vector<PendingGpuDeposit> secondBatch = sim.consumePendingGpuDeposits();
    QCOMPARE(secondBatch.size(), size_t(1));
    QCOMPARE(secondBatch[0].row, 0);
    QCOMPARE(secondBatch[0].bin, 7);
    QCOMPARE(secondBatch[0].fixedAmount, uint32_t(750));
    QVERIFY2(sim.consumePendingGpuDeposits().empty(),
             "Pending deposit queue and carry should be drained after two consumes");

    double queuedMass = 0.0;
    for (const PendingGpuDeposit &entry : firstBatch) {
        queuedMass += static_cast<double>(entry.fixedAmount) * 0.001;
    }
    for (const PendingGpuDeposit &entry : secondBatch) {
        queuedMass += static_cast<double>(entry.fixedAmount) * 0.001;
    }
    const double totalAccounted =
        queuedMass + static_cast<double>(sim.bufferedSlideMass());
    const double expectedTotal =
        static_cast<double>(kQueueSlots) * 0.5 + 0.25 + 0.75;
    QVERIFY2(std::abs(totalAccounted - expectedTotal) <= 1e-5,
             qPrintable(QStringLiteral("Deposit row overflow lost or duplicated mass: accounted=%1 "
                                       "expected=%2 queued=%3 buffered=%4")
                            .arg(totalAccounted, 0, 'f', 5)
                            .arg(expectedTotal, 0, 'f', 5)
                            .arg(queuedMass, 0, 'f', 5)
                            .arg(sim.bufferedSlideMass(), 0, 'f', 5)));
    QVERIFY(sim.clumps().empty());
    QCOMPARE(sim.totalClumpMassSpawned(), 0.0f);
    qInfo().noquote() << QStringLiteral("A3 deposit row fidelity: queueBatch1=%1 batch2=%2 "
                                         "row5Bucket=%3 buffered=%4 total=%5/%6")
                             .arg(firstBatch.size())
                             .arg(secondBatch.size())
                             .arg(rowBucketMass(5), 0, 'f', 4)
                             .arg(sim.bufferedSlideMass(), 0, 'f', 4)
                             .arg(totalAccounted, 0, 'f', 4)
                             .arg(expectedTotal, 0, 'f', 4);
}

#include <QSocketNotifier>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

class FakeHyprlandServer
{
public:
    QByteArray cursorReply = QByteArrayLiteral("0,0");
    QByteArray clientsReply = QByteArrayLiteral("[]");
    QByteArray layersReply = QByteArrayLiteral("{}");
    bool dropConnections = false;
    int requestCount = 0;

    ~FakeHyprlandServer() { stop(); }

    bool start(const QString &socketPath)
    {
        stop();
        QDir().mkpath(QFileInfo(socketPath).absolutePath());
        QFile::remove(socketPath);
        const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return false;
        }
        sockaddr_un addr{};
        const QByteArray encoded = socketPath.toUtf8();
        if (encoded.isEmpty() || static_cast<size_t>(encoded.size()) >= sizeof(addr.sun_path)) {
            ::close(fd);
            return false;
        }
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, encoded.constData(), static_cast<size_t>(encoded.size()) + 1);
        if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 ||
            ::listen(fd, 16) != 0) {
            ::close(fd);
            QFile::remove(socketPath);
            return false;
        }
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
        m_listenFd = fd;
        m_path = socketPath;
        m_notifier = std::make_unique<QSocketNotifier>(m_listenFd, QSocketNotifier::Read);
        QObject::connect(m_notifier.get(), &QSocketNotifier::activated, m_notifier.get(),
                         [this]() { acceptConnections(); });
        return true;
    }

    void stop()
    {
        for (auto &client : m_clients) {
            if (client->notifier) {
                client->notifier->setEnabled(false);
                client->notifier.reset();
            }
            if (client->fd >= 0) {
                ::close(client->fd);
                client->fd = -1;
            }
        }
        m_clients.clear();
        if (m_notifier) {
            m_notifier->setEnabled(false);
            m_notifier.reset();
        }
        if (m_listenFd >= 0) {
            ::close(m_listenFd);
            m_listenFd = -1;
        }
        if (!m_path.isEmpty()) {
            QFile::remove(m_path);
            m_path.clear();
        }
    }

private:
    struct Client
    {
        int fd = -1;
        QByteArray request;
        std::unique_ptr<QSocketNotifier> notifier;
    };

    void acceptConnections()
    {
        for (;;) {
            const int fd = ::accept(m_listenFd, nullptr, nullptr);
            if (fd < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (dropConnections) {
                ::close(fd);
                continue;
            }
            auto client = std::make_unique<Client>();
            client->fd = fd;
            Client *raw = client.get();
            m_clients.push_back(std::move(client));
            raw->notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
            QObject::connect(raw->notifier.get(), &QSocketNotifier::activated, raw->notifier.get(),
                             [this, raw]() { onClientReadable(raw); });
        }
    }

    static bool sendAll(int fd, const QByteArray &data)
    {
        ssize_t written = 0;
        while (written < data.size()) {
            const ssize_t n = ::send(fd, data.constData() + written,
                                     static_cast<size_t>(data.size() - written), MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            written += n;
        }
        return true;
    }

    void closeClient(Client *client)
    {
        if (client->notifier) {
            client->notifier->setEnabled(false);
            client->notifier.reset();
        }
        if (client->fd >= 0) {
            ::close(client->fd);
            client->fd = -1;
        }
        m_clients.erase(std::remove_if(m_clients.begin(), m_clients.end(),
                                       [client](const std::unique_ptr<Client> &ptr) {
                                           return ptr.get() == client;
                                       }),
                        m_clients.end());
    }

    void onClientReadable(Client *client)
    {
        char buf[4096];
        const ssize_t n = ::read(client->fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) {
            return;
        }
        if (n <= 0) {
            closeClient(client);
            return;
        }
        client->request.append(buf, static_cast<qsizetype>(n));
        const QByteArray &req = client->request;
        QByteArray reply;
        bool ready = false;
        if (req.startsWith("cursorpos")) {
            reply = cursorReply;
            ready = true;
        } else if (req.startsWith("j/clients")) {
            reply = clientsReply;
            ready = true;
        } else if (req.startsWith("j/layers")) {
            reply = layersReply;
            ready = true;
        } else if (req.size() > 64) {
            closeClient(client);
            return;
        }
        if (ready) {
            ++requestCount;
            if (!dropConnections && !reply.isNull()) {
                sendAll(client->fd, reply);
            }
            closeClient(client);
        }
    }

    int m_listenFd = -1;
    QString m_path;
    std::unique_ptr<QSocketNotifier> m_notifier;
    std::vector<std::unique_ptr<Client>> m_clients;
};

class ScopedEnvVar
{
public:
    explicit ScopedEnvVar(const char *name)
        : m_name(name)
        , m_wasSet(qEnvironmentVariableIsSet(name))
        , m_value(qgetenv(name))
    {
    }
    ~ScopedEnvVar()
    {
        if (m_wasSet) {
            qputenv(m_name.constData(), m_value);
        } else {
            qunsetenv(m_name.constData());
        }
    }
    ScopedEnvVar(const ScopedEnvVar &) = delete;
    ScopedEnvVar &operator=(const ScopedEnvVar &) = delete;

private:
    QByteArray m_name;
    bool m_wasSet = false;
    QByteArray m_value;
};

} // namespace

void TestLinuxSnow::testWlrootsParsingAndFiltering()
{
    // Cursor numeric validation: non-finite / out-of-range rejected.
    QPointF pos;
    QVERIFY(WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("912, 404"), pos));
    QCOMPARE(pos, QPointF(912.0, 404.0));
    QVERIFY(!WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("nan,404"), pos));
    QVERIFY(!WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("inf, 10"), pos));
    QVERIFY(!WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("1e309,0"), pos));
    QVERIFY(!WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("9999999999,0"), pos));
    QVERIFY(!WlrootsBridge::parseHyprlandCursorText(QByteArrayLiteral("10"), pos));

    // Hyprland clients: valid empty array clears active-window outputs.
    QString activeCls = QStringLiteral("stale");
    bool activeFs = true;
    QRectF activeRect(1.0, 2.0, 3.0, 4.0);
    bool valid = false;
    const auto emptyWins = WlrootsBridge::parseHyprlandClientsJson(
        QByteArrayLiteral("[]"), nullptr, &activeCls, &activeFs, &activeRect, &valid);
    QVERIFY(valid);
    QVERIFY(emptyWins.isEmpty());
    QVERIFY(activeCls.isEmpty());
    QVERIFY(!activeFs);
    QVERIFY(!activeRect.isValid());

    // Hyprland fullscreen == 2 is a fullscreen mode: active is fullscreen and the
    // window is excluded from snow surfaces.
    const auto fs2Wins = WlrootsBridge::parseHyprlandClientsJson(
        QByteArrayLiteral(R"([{"address":"0x9","mapped":true,"hidden":false,"at":[0,0],"size":[1920,1080],"class":"vlc","fullscreen":2,"floating":false,"focusHistoryID":0}])"),
        nullptr, &activeCls, &activeFs, &activeRect, &valid);
    QVERIFY(valid);
    QVERIFY(fs2Wins.isEmpty());
    QCOMPARE(activeCls, QStringLiteral("vlc"));
    QVERIFY(activeFs);
    QVERIFY(activeRect.isValid());

    // Truncated / malformed JSON is rejected (outValid=false) and clears outputs.
    activeCls = QStringLiteral("stale");
    activeFs = true;
    activeRect = QRectF(1.0, 2.0, 3.0, 4.0);
    QVERIFY(WlrootsBridge::parseHyprlandClientsJson(
                QByteArrayLiteral("{\"truncated\":"), nullptr,
                &activeCls, &activeFs, &activeRect, &valid).isEmpty());
    QVERIFY(!valid);
    QVERIFY(activeCls.isEmpty());
    QVERIFY(!activeFs);
    QVERIFY(!activeRect.isValid());
    // Out-of-range JSON numbers are skipped rather than producing invalid geometry.
    const auto badNumWins = WlrootsBridge::parseHyprlandClientsJson(
        QByteArrayLiteral(R"([{"address":"0x8","mapped":true,"at":[1e300,0],"size":[100,100],"class":"kitty"}])"),
        nullptr, nullptr, nullptr, nullptr, &valid);
    QVERIFY(valid);
    QVERIFY(badNumWins.isEmpty());

    // Layer filtering: vertical panels accepted; notifications/overlay excluded.
    valid = false;
    const auto layers = WlrootsBridge::parseHyprlandLayersJson(QByteArrayLiteral(R"({
        "eDP-1":{"levels":{
            "0":[{"namespace":"swaybg","x":0,"y":0,"w":1920,"h":1080}],
            "1":[{"namespace":"waybar-left","x":0,"y":0,"w":48,"h":1080}],
            "2":[
                {"namespace":"waybar","x":0,"y":1040,"w":1920,"h":40},
                {"namespace":"notifications","x":1500,"y":20,"w":400,"h":120},
                {"namespace":"dunst","x":1500,"y":160,"w":350,"h":80}
            ],
            "3":[{"namespace":"waybar","x":0,"y":0,"w":200,"h":40}]
        }}
    })"), &valid);
    QVERIFY(valid);
    QCOMPARE(layers.size(), 2);
    QVERIFY(layers.contains(QRectF(0.0, 0.0, 48.0, 1080.0)));
    QVERIFY(layers.contains(QRectF(0.0, 1040.0, 1920.0, 40.0)));
    QVERIFY(!layers.contains(QRectF(0.0, 0.0, 1920.0, 1080.0)));
    QVERIFY(!layers.contains(QRectF(1500.0, 20.0, 400.0, 120.0)));
    QVERIFY(!layers.contains(QRectF(1500.0, 160.0, 350.0, 80.0)));
    QVERIFY(!layers.contains(QRectF(0.0, 0.0, 200.0, 40.0)));

    QVERIFY(WlrootsBridge::parseHyprlandLayersJson(
                QByteArrayLiteral("{\"eDP-1\":{\"levels\":"), &valid).isEmpty());
    QVERIFY(!valid);
    QVERIFY(WlrootsBridge::parseHyprlandLayersJson(QByteArrayLiteral("[]"), &valid).isEmpty());
    QVERIFY(!valid);

    // Sway: floating_con wrapper propagates floating stacking bonus to leaf pid;
    // dockarea under a hidden workspace is skipped; truncated tree rejected.
    QVector<QRectF> docks;
    QString sActive = QStringLiteral("stale");
    bool sFs = true;
    QRectF sRect(1.0, 2.0, 3.0, 4.0);
    valid = false;
    const auto sWins = WlrootsBridge::parseSwayTreeJson(QByteArrayLiteral(R"({
        "type":"root",
        "nodes":[{
            "type":"output","name":"DP-1","active":true,
            "nodes":[
                {"type":"workspace","visible":false,"nodes":[
                    {"type":"dockarea","rect":{"x":0,"y":0,"width":1920,"height":32}}
                ]},
                {"type":"workspace","visible":true,"nodes":[
                    {"type":"dockarea","rect":{"x":0,"y":1050,"width":1920,"height":30}},
                    {"type":"con","id":10,"pid":111,"visible":true,"focused":true,"app_id":"foot","fullscreen_mode":0,"rect":{"x":50,"y":60,"width":800,"height":500}}
                ],"floating_nodes":[
                    {"type":"floating_con","nodes":[
                        {"type":"con","id":11,"pid":222,"visible":true,"focused":false,"app_id":"mpv","fullscreen_mode":0,"rect":{"x":100,"y":100,"width":400,"height":300}}
                    ]}
                ]}
            ]
        }]
    })"), &docks, &sActive, &sFs, &sRect, &valid);
    QVERIFY(valid);
    QCOMPARE(docks.size(), 1);
    QCOMPARE(docks[0], QRectF(0.0, 1050.0, 1920.0, 30.0));
    QCOMPARE(sWins.size(), 2);
    QCOMPARE(sActive, QStringLiteral("foot"));
    QVERIFY(!sFs);
    int tiledStacking = -1;
    int floatingStacking = -1;
    for (const WindowSurfaceInfo &w : sWins) {
        if (w.resourceClass == QStringLiteral("foot")) {
            tiledStacking = w.stackingOrder;
        } else if (w.resourceClass == QStringLiteral("mpv")) {
            floatingStacking = w.stackingOrder;
        }
    }
    QVERIFY(tiledStacking >= 0);
    QVERIFY(floatingStacking >= 100000);
    QVERIFY(floatingStacking > tiledStacking);

    QVERIFY(WlrootsBridge::parseSwayTreeJson(
                QByteArrayLiteral("{\"type\":\"root\""), &docks,
                &sActive, &sFs, &sRect, &valid).isEmpty());
    QVERIFY(!valid);
    QVERIFY(docks.isEmpty());
    QVERIFY(sActive.isEmpty());
    QVERIFY(!sFs);
    QVERIFY(!sRect.isValid());

    // Sway IPC header validation (magic, message type, capped payload length).
    const QByteArray req = WlrootsBridge::buildSwayIpcRequest(4u);
    QCOMPARE(req.size(), 14);
    QVERIFY(req.startsWith(QByteArrayLiteral("i3-ipc")));
    uint32_t payloadLen = 0;
    uint32_t replyLen = 123;
    QByteArray header = req;
    header[0] = 'x';
    QVERIFY(!WlrootsBridge::parseSwayIpcReplyHeader(header, 4u, &payloadLen));
    header = req;
    std::memcpy(header.data() + 6, &replyLen, sizeof(replyLen));
    QVERIFY(WlrootsBridge::parseSwayIpcReplyHeader(header, 4u, &payloadLen));
    QCOMPARE(payloadLen, 123u);
    QVERIFY(!WlrootsBridge::parseSwayIpcReplyHeader(header, 5u, &payloadLen));
    replyLen = 5u * 1024u * 1024u;
    std::memcpy(header.data() + 6, &replyLen, sizeof(replyLen));
    QVERIFY(!WlrootsBridge::parseSwayIpcReplyHeader(header, 4u, &payloadLen));
    QVERIFY(!WlrootsBridge::parseSwayIpcReplyHeader(QByteArrayLiteral("short"), 4u, &payloadLen));
}

void TestLinuxSnow::testWlrootsBridgeStaleStateAndReconnect()
{
    ScopedEnvVar savedHypr(QByteArrayLiteral("HYPRLAND_INSTANCE_SIGNATURE").constData());
    ScopedEnvVar savedSway(QByteArrayLiteral("SWAYSOCK").constData());
    const QString sig = QStringLiteral("lswlroots-group-f-test");
    const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR", QStringLiteral("/tmp"));
    const QString socketPath = runtimeDir + QStringLiteral("/hypr/") + sig +
                               QStringLiteral("/.socket.sock");
    qputenv("HYPRLAND_INSTANCE_SIGNATURE", sig.toUtf8());
    qunsetenv("SWAYSOCK");

    FakeHyprlandServer server;
    QVERIFY(server.start(socketPath));
    server.cursorReply = QByteArrayLiteral("912,404");
    server.clientsReply = QByteArrayLiteral(R"([{"address":"0x1","mapped":true,"hidden":false,"at":[120,80],"size":[900,600],"class":"kitty","fullscreen":0,"floating":false,"focusHistoryID":0}])");
    server.layersReply = QByteArrayLiteral(R"({"eDP-1":{"levels":{"2":[{"namespace":"waybar","x":0,"y":1040,"w":1920,"h":40}]}}})");

    int windowsSignalCount = 0;
    int docksSignalCount = 0;
    int activeSignalCount = 0;
    bool connectedState = false;
    bool connectedFalseSeen = false;
    QVector<WindowSurfaceInfo> lastWindows;
    QVector<QRectF> lastDocks;
    QString lastActiveClass;
    bool lastActiveFs = true;
    QRectF lastActiveRect;
    QPointF lastCursor(-1.0, -1.0);

    {
        WlrootsBridge bridge;
        QObject::connect(&bridge, &WlrootsBridge::windowsChanged, &bridge,
                         [&](const QVector<WindowSurfaceInfo> &wins) {
                             ++windowsSignalCount;
                             lastWindows = wins;
                         });
        QObject::connect(&bridge, &WlrootsBridge::docksChanged, &bridge,
                         [&](const QVector<QRectF> &docks) {
                             ++docksSignalCount;
                             lastDocks = docks;
                         });
        QObject::connect(&bridge, &WlrootsBridge::activeWindowRectChanged, &bridge,
                         [&](const QString &cls, bool fs, const QRectF &rect) {
                             ++activeSignalCount;
                             lastActiveClass = cls;
                             lastActiveFs = fs;
                             lastActiveRect = rect;
                         });
        QObject::connect(&bridge, &WlrootsBridge::bridgeConnectedChanged, &bridge,
                         [&](bool connected) {
                             connectedState = connected;
                             if (!connected) {
                                 connectedFalseSeen = true;
                             }
                         });
        QObject::connect(&bridge, &WlrootsBridge::cursorMoved, &bridge,
                         [&](const QPointF &p) { lastCursor = p; });

        QVERIFY(bridge.start());
        // Probe is asynchronous: start() does not claim connected before a real reply.
        QVERIFY(!bridge.isConnected());
        QTRY_VERIFY_WITH_TIMEOUT(connectedState, 3000);
        QVERIFY(bridge.isConnected());
        QTRY_VERIFY_WITH_TIMEOUT(lastCursor == QPointF(912.0, 404.0), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(windowsSignalCount >= 1, 3000);
        QCOMPARE(lastWindows.size(), 1);
        QCOMPARE(lastWindows[0].resourceClass, QStringLiteral("kitty"));
        QTRY_VERIFY_WITH_TIMEOUT(docksSignalCount >= 1, 3000);
        QCOMPARE(lastDocks.size(), 1);
        QCOMPARE(lastDocks[0], QRectF(0.0, 1040.0, 1920.0, 40.0));
        QTRY_VERIFY_WITH_TIMEOUT(activeSignalCount >= 1, 3000);
        QCOMPARE(lastActiveClass, QStringLiteral("kitty"));
        QVERIFY(!lastActiveFs);

        // Successful empty parse clears windows, docks and active window.
        server.cursorReply = QByteArrayLiteral("913,405");
        server.clientsReply = QByteArrayLiteral("[]");
        server.layersReply = QByteArrayLiteral("{}");
        QTRY_VERIFY_WITH_TIMEOUT(lastCursor == QPointF(913.0, 405.0), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastWindows.isEmpty(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastDocks.isEmpty(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastActiveClass.isEmpty() && !lastActiveRect.isValid() && !lastActiveFs, 3000);
        QVERIFY(windowsSignalCount >= 2);
        QVERIFY(docksSignalCount >= 2);
        QVERIFY(activeSignalCount >= 2);

        // Suspension stops polling until resumed.
        bridge.setSuspended(true);
        QVERIFY(bridge.isSuspended());
        int stableRequestCount = -1;
        int quietMs = 0;
        for (int i = 0; i < 40 && quietMs < 60; ++i) {
            QTest::qWait(10);
            if (server.requestCount == stableRequestCount) {
                quietMs += 10;
            } else {
                stableRequestCount = server.requestCount;
                quietMs = 0;
            }
        }
        const int requestsWhileSuspended = stableRequestCount;
        QTest::qWait(120);
        QCOMPARE(server.requestCount, requestsWhileSuspended);
        bridge.setSuspended(false);
        QVERIFY(!bridge.isSuspended());
        QTRY_VERIFY_WITH_TIMEOUT(server.requestCount > requestsWhileSuspended, 3000);
        QVERIFY(bridge.isConnected());

        // Restore non-empty state, then reject malformed JSON without state changes.
        server.cursorReply = QByteArrayLiteral("950,450");
        server.clientsReply = QByteArrayLiteral(R"([{"address":"0x1","mapped":true,"hidden":false,"at":[120,80],"size":[900,600],"class":"kitty","fullscreen":0,"floating":false,"focusHistoryID":0}])");
        server.layersReply = QByteArrayLiteral(R"({"eDP-1":{"levels":{"2":[{"namespace":"waybar","x":0,"y":1040,"w":1920,"h":40}]}}})");
        QTRY_VERIFY_WITH_TIMEOUT(lastCursor == QPointF(950.0, 450.0), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastWindows.size() == 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastDocks.size() == 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!lastActiveClass.isEmpty(), 3000);

        const int windowsBeforeMalformed = windowsSignalCount;
        const int docksBeforeMalformed = docksSignalCount;
        const int activeBeforeMalformed = activeSignalCount;
        server.clientsReply = QByteArrayLiteral("{\"truncated\":");
        QTest::qWait(60);
        QCOMPARE(windowsSignalCount, windowsBeforeMalformed);
        QCOMPARE(docksSignalCount, docksBeforeMalformed);
        QCOMPARE(activeSignalCount, activeBeforeMalformed);
        QCOMPARE(lastWindows.size(), 1);
        QCOMPARE(lastActiveClass, QStringLiteral("kitty"));
        QVERIFY(bridge.isConnected());

        // Recover with a valid empty reply so the failure counter resets.
        server.clientsReply = QByteArrayLiteral("[]");
        server.layersReply = QByteArrayLiteral("{}");
        server.cursorReply = QByteArrayLiteral("960,460");
        QTRY_VERIFY_WITH_TIMEOUT(lastCursor == QPointF(960.0, 460.0), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bridge.consecutiveFailures() == 0, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(lastWindows.isEmpty(), 3000);

        // Repeated IPC failures reach the threshold -> disconnected + backoff.
        connectedFalseSeen = false;
        server.dropConnections = true;
        QTRY_VERIFY_WITH_TIMEOUT(connectedFalseSeen, 5000);
        QVERIFY(!bridge.isConnected());
        QVERIFY(!connectedState);
        QVERIFY(bridge.consecutiveFailures() >= WlrootsBridge::kMaxConsecutiveFailures);

        // Compositor socket accepts again -> reconnect emits connected(true).
        server.dropConnections = false;
        QTRY_VERIFY_WITH_TIMEOUT(bridge.isConnected(), 5000);
        QVERIFY(connectedState);
    }
}

void TestLinuxSnow::testComputeToCpuHandoffPreservesHeightsDepositsTail()
{
    SnowSimulation sim;
    sim.setSeed(7771u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = true;
    cfg.windowSlideScale = 1.0f;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);
    sim.setComputeMode(true);

    WindowSurfaceInfo w1;
    w1.id = QStringLiteral("handoff-win-1");
    w1.rect = QRectF(50.0, 200.0, 300.0, 200.0);
    w1.stackingOrder = 1;
    WindowSurfaceInfo w2;
    w2.id = QStringLiteral("handoff-win-2");
    w2.rect = QRectF(500.0, 200.0, 300.0, 200.0);
    w2.stackingOrder = 2;
    sim.setWindowsGlobal({w1, w2});
    sim.clearAccumulation();
    QVERIFY(sim.surfaces().size() >= 3);
    QCOMPARE(sim.surfaces()[0].kind, SurfaceKind::Bottom);
    QCOMPARE(sim.surfaces()[1].kind, SurfaceKind::Window);
    QCOMPARE(sim.surfaces()[2].kind, SurfaceKind::Window);

    const int bottomBins = static_cast<int>(sim.surfaces()[0].heights.size());
    const int win1Bins = static_cast<int>(sim.surfaces()[1].heights.size());
    const int win2Bins = static_cast<int>(sim.surfaces()[2].heights.size());
    QVERIFY(bottomBins >= 32);
    QVERIFY(win1Bins >= 80);
    QVERIFY(win2Bins >= 80);

    // Seed authoritative GPU rows and read them back through syncGpuHeights (the handoff
    // height path), including the hasSnow recomputation when a row goes empty.
    std::vector<float> bottomSeed(static_cast<size_t>(bottomBins), 1.0f);
    std::vector<float> win1Seed(static_cast<size_t>(win1Bins), 2.0f);
    std::vector<float> win2Seed(static_cast<size_t>(win2Bins), 3.0f);
    std::vector<float> zeroSeed(static_cast<size_t>(win2Bins), 0.0f);
    sim.syncGpuHeights(0, bottomSeed.data(), bottomBins);
    sim.syncGpuHeights(1, win1Seed.data(), win1Bins);
    sim.syncGpuHeights(2, zeroSeed.data(), win2Bins);
    QVERIFY(!sim.surfaces()[2].hasSnow);
    sim.syncGpuHeights(2, win2Seed.data(), win2Bins);
    QVERIFY(sim.surfaces()[2].hasSnow);
    for (int b = 0; b < win1Bins; ++b) {
        QVERIFY(std::abs(sim.surfaces()[1].heights[static_cast<size_t>(b)] - 2.0f) < 1e-5f);
    }

    auto heightTotal = [&]() {
        double sum = 0.0;
        for (const AccumSurface &s : sim.surfaces()) {
            for (float h : s.heights) {
                sum += static_cast<double>(h);
            }
        }
        return sum;
    };
    const double beforeFlush = heightTotal();

    // Fill all 32 pending-deposit slots across window rows 1..2, then enqueue a row-0 deposit
    // that must ride the bounded overflow carry; both must survive the handoff flush.
    constexpr size_t kQueueSlots = SnowSimulation::kMaxPendingGpuDeposits;
    QCOMPARE(kQueueSlots, size_t(32));
    for (int row = 1; row <= 2; ++row) {
        for (int j = 0; j < 16; ++j) {
            sim.enqueueGpuDeposit(10 + j * 4, 0.5f, row);
        }
    }
    sim.enqueueGpuDeposit(7, 0.75f, 0);
    const double expectedDepositMass = 32.0 * 0.5 + 0.75;

    // Slide-event tail drain parks a sub-threshold event on window row 1's slide buckets.
    sim.applyGpuSlideEvents(std::vector<GpuSlideEvent>{GpuSlideEvent{1, 20, 0.25f}}, 0.0f);
    QVERIFY2(std::abs(sim.bufferedSlideMass() - 0.25f) <= 1e-5f,
             qPrintable(QStringLiteral("Slide tail event did not park: buffered=%1")
                            .arg(sim.bufferedSlideMass(), 0, 'f', 5)));

    sim.flushPendingGpuDepositsToCpu();
    const double afterFlush = heightTotal();
    QVERIFY2(std::abs((afterFlush - beforeFlush) - expectedDepositMass) <= 0.05,
             qPrintable(QStringLiteral("Handoff deposit flush mass mismatch: delta=%1 expected=%2")
                            .arg(afterFlush - beforeFlush, 0, 'f', 4)
                            .arg(expectedDepositMass, 0, 'f', 4)));
    QVERIFY2(sim.consumePendingGpuDeposits().empty(),
             "Pending deposit queue/carry should be drained by the CPU handoff flush");
    QVERIFY2(std::abs(sim.bufferedSlideMass() - 0.25f) <= 1e-5f,
             "Pending deposit flush must not disturb parked slide-tail mass");
    QVERIFY(sim.clumps().empty());
    QVERIFY(!sim.surfaces()[0].heights.empty());

    // Full texture invalidation bumps every surface revision and marks accumulation dirty.
    std::vector<uint32_t> revisionsBefore;
    revisionsBefore.reserve(sim.surfaces().size());
    for (const AccumSurface &s : sim.surfaces()) {
        revisionsBefore.push_back(s.textureRevision);
    }
    (void)sim.consumeAccumulationDirty();
    sim.markAllSurfaceTexturesDirty();
    for (size_t i = 0; i < sim.surfaces().size(); ++i) {
        QCOMPARE(sim.surfaces()[i].textureRevision, revisionsBefore[i] + 1u);
    }
    QVERIFY(sim.accumulationDirty());

    // Particle readback restores GPU particle state into the CPU pool and resyncs instances.
    const int activeCount = sim.activeParticleCount();
    QVERIFY(activeCount > 0);
    std::vector<GpuParticleData> pool = sim.exportGpuParticlePool();
    QVERIFY(static_cast<int>(pool.size()) >= activeCount);
    pool[0].x = 123.5f;
    pool[0].y = 234.5f;
    pool[0].vx = -45.0f;
    pool[0].vy = 67.0f;
    pool[0].phase = 4.0f;
    sim.importGpuParticlePool(pool, activeCount);
    const std::vector<GpuParticleData> imported = sim.exportGpuParticlePool();
    QVERIFY(std::abs(imported[0].x - 123.5f) < 1e-4f);
    QVERIFY(std::abs(imported[0].y - 234.5f) < 1e-4f);
    QVERIFY(std::abs(imported[0].vx + 45.0f) < 1e-4f);
    QVERIFY(std::abs(imported[0].vy - 67.0f) < 1e-4f);
    QVERIFY(std::abs(imported[0].phase - 4.0f) < 1e-4f);
    QCOMPARE(sim.activeParticleCount(), activeCount);
    QVERIFY(!sim.instances().empty());
    QVERIFY(std::abs(sim.instances()[0].x - 123.5f) < 1e-4f);

    sim.setComputeMode(false);
    QVERIFY(!sim.isComputeMode());
    QVERIFY(sim.accumulationDirty());
    qInfo().noquote() << QStringLiteral("compute->CPU handoff: heightDelta=%1 deposits=%2 "
                                        "tailBuffered=%3 particles=%4")
                             .arg(afterFlush - beforeFlush, 0, 'f', 3)
                             .arg(expectedDepositMass, 0, 'f', 3)
                             .arg(sim.bufferedSlideMass(), 0, 'f', 3)
                             .arg(activeCount);
}

void TestLinuxSnow::testComputeClippedEdgeLossEmission()
{
    auto makeConfig = [](bool slideEnabled) {
        SnowConfig cfg;
        cfg.flakeDensity = 100;
        cfg.fallSpeed = 0.2f;
        cfg.windStrength = 0.0f;
        cfg.autoGustsEnabled = false;
        cfg.meltRate = 0.0f;
        cfg.mouseRepulsionForce = 0.0f;
        cfg.cursorAccumulationEnabled = false;
        cfg.cursorShoveEnabled = false;
        cfg.iciclesEnabled = false;
        cfg.reindeerEnabled = false;
        cfg.windowSnowEnabled = true;
        cfg.windowShakeAvalanche = false;
        cfg.windowSlideEnabled = slideEnabled;
        cfg.windowSlideScale = 1.0f;
        cfg.accumulationHeightLimit = 24.0f;
        return cfg;
    };
    auto makeWindow = []() {
        WindowSurfaceInfo w;
        w.id = QStringLiteral("clip-win");
        w.rect = QRectF(100.0, 200.0, 400.0, 200.0);
        w.stackingOrder = 1;
        return w;
    };
    auto seedWindowRow = [](SnowSimulation &sim) {
        const int bins = static_cast<int>(sim.surfaces()[1].heights.size());
        std::vector<float> seed(static_cast<size_t>(bins), 2.0f);
        sim.syncGpuHeights(1, seed.data(), bins);
        return bins;
    };

    // Slide on: clipped-off left columns become falling clumps (mass = 50 clipped bins * 2 px).
    {
        SnowSimulation sim;
        sim.setSeed(8881u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(makeConfig(true));
        sim.setComputeMode(true);
        WindowSurfaceInfo win = makeWindow();
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
        QCOMPARE(seedWindowRow(sim), 200);

        // Shift the window off the left edge: clipBinOffset goes 0 -> 50, clipping 50 source bins.
        win.rect = QRectF(-100.0, 200.0, 400.0, 200.0);
        sim.setWindowsGlobal({win});
        QCOMPARE(static_cast<int>(sim.surfaces()[1].heights.size()), 150);
        const int newBins = static_cast<int>(sim.surfaces()[1].heights.size());
        QVERIFY2(sim.clumps().empty() && std::abs(sim.totalClumpMassSpawned()) <= 1e-6f,
                 "Compute mode setWindowsGlobal must not spawn CPU resample-loss clumps");
        QVERIFY(std::abs(sim.bufferedSlideMass()) <= 1e-6f);

        const float leftLossPx = 50.0f * 2.0f;
        sim.routeGpuClippedEdgeLoss(1, newBins, leftLossPx, 0.0f);
        double clumpMass = 0.0;
        for (const SnowClump &c : sim.clumps()) {
            clumpMass += static_cast<double>(c.mass);
        }
        QVERIFY2(!sim.clumps().empty(), "Clipped edge loss did not emit slide clumps");
        const double accounted = clumpMass + static_cast<double>(sim.bufferedSlideMass());
        QVERIFY2(std::abs(accounted - static_cast<double>(leftLossPx)) <= 1e-2,
                 qPrintable(QStringLiteral("Clipped edge loss not conserved: clumps=%1 buffered=%2 "
                                           "expected=%3")
                                .arg(clumpMass, 0, 'f', 3)
                                .arg(sim.bufferedSlideMass(), 0, 'f', 3)
                                .arg(leftLossPx, 0, 'f', 3)));
        qInfo().noquote() << QStringLiteral("clipped edge slide-on: clumps=%1 clumpMass=%2 buffered=%3")
                                 .arg(sim.clumps().size())
                                 .arg(clumpMass, 0, 'f', 3)
                                 .arg(sim.bufferedSlideMass(), 0, 'f', 3);
    }

    // Slide off: clipped-off columns queue bottom-row GPU deposits without spawning clumps.
    {
        SnowSimulation sim;
        sim.setSeed(8882u);
        sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim.applyConfig(makeConfig(false));
        sim.setComputeMode(true);
        WindowSurfaceInfo win = makeWindow();
        sim.setWindowsGlobal({win});
        sim.clearAccumulation();
        QCOMPARE(seedWindowRow(sim), 200);
        const double bottomBefore = [&]() {
            double sum = 0.0;
            for (float h : sim.surfaces()[0].heights) {
                sum += static_cast<double>(h);
            }
            return sum;
        }();

        win.rect = QRectF(-100.0, 200.0, 400.0, 200.0);
        sim.setWindowsGlobal({win});
        const int newBins = static_cast<int>(sim.surfaces()[1].heights.size());
        QCOMPARE(newBins, 150);
        QVERIFY2(sim.clumps().empty() && std::abs(sim.totalClumpMassSpawned()) <= 1e-6f,
                 "Compute mode setWindowsGlobal must not spawn CPU slide-off loss deposits");
        const double bottomAfterMove = [&]() {
            double sum = 0.0;
            for (float h : sim.surfaces()[0].heights) {
                sum += static_cast<double>(h);
            }
            return sum;
        }();
        QVERIFY(std::abs(bottomAfterMove - bottomBefore) <= 1e-4);

        sim.routeGpuClippedEdgeLoss(1, newBins, 100.0f, 40.0f);
        QVERIFY2(sim.clumps().empty(), "Slide-off clipped edge loss must not spawn clumps");
        const std::vector<PendingGpuDeposit> queued = sim.consumePendingGpuDeposits();
        QVERIFY(!queued.empty());
        double queuedMass = 0.0;
        for (const PendingGpuDeposit &dep : queued) {
            QCOMPARE(dep.row, 0);
            queuedMass += static_cast<double>(dep.fixedAmount) * 0.001;
        }
        QVERIFY2(std::abs(queuedMass - 140.0) <= 1e-3,
                 qPrintable(QStringLiteral("Slide-off clipped edge deposits mismatch: mass=%1 expected=140")
                                .arg(queuedMass, 0, 'f', 4)));
        QVERIFY(std::abs(sim.bufferedSlideMass()) <= 1e-6f);
        qInfo().noquote() << QStringLiteral("clipped edge slide-off: queuedEntries=%1 queuedMass=%2")
                                 .arg(queued.size())
                                 .arg(queuedMass, 0, 'f', 3);
    }
}

void TestLinuxSnow::testPausedAccumDoesNotAdvanceMeltOrDrift()
{
    // Shared compute-mode accumulation clock rule: a paused frame contributes zero
    // accumulation dt even if an interval accumulated before pausing, so the accum shader
    // gets uDt == 0 (no drift/melt while paused).
    QCOMPARE(SnowSimulation::resolveComputeAccumDt(true, 0.10f, 0.016f), 0.0f);
    QCOMPARE(SnowSimulation::resolveComputeAccumDt(true, 0.0f, 0.016f), 0.0f);
    QCOMPARE(SnowSimulation::resolveComputeAccumDt(true, 0.10f, 0.0f), 0.0f);
    QVERIFY(std::abs(SnowSimulation::resolveComputeAccumDt(false, 0.05f, 0.016f) - 0.05f) < 1e-6f);
    QVERIFY(std::abs(SnowSimulation::resolveComputeAccumDt(false, 0.0f, 0.016f) - 0.016f) < 1e-6f);
    QCOMPARE(SnowSimulation::resolveComputeAccumDt(false, 0.0f, 0.0f), 0.0f);

    // CPU-side pause sanity: a zero-dt step must not advance time or melt/drift heights.
    SnowSimulation sim;
    sim.setSeed(9091u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 80.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 20.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.accumulationHeightLimit = 24.0f;
    sim.applyConfig(cfg);
    sim.setComputeMode(true);
    sim.clearAccumulation();
    const int bottomBins = static_cast<int>(sim.surfaces()[0].heights.size());
    std::vector<float> seed(static_cast<size_t>(bottomBins), 4.0f);
    sim.syncGpuHeights(0, seed.data(), bottomBins);
    const float timeBefore = sim.elapsedTime();
    const std::vector<float> heightsBefore = sim.surfaces()[0].heights;
    const GlobalSleighState sleigh{};
    sim.step(0.0f, sleigh);
    sim.stepGpuAux(0.0f, sleigh);
    QCOMPARE(sim.elapsedTime(), timeBefore);
    QCOMPARE(sim.surfaces()[0].heights, heightsBefore);
}

void TestLinuxSnow::testCarveCraterClearsHasSnowWhenEmpty()
{
    SnowSimulation sim;
    sim.setSeed(9191u);
    sim.resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = false;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.windowSlideEnabled = false;
    cfg.accumulationHeightLimit = 24.0f;
    cfg.snowballEnabled = true;
    cfg.snowballScale = 1.0f;
    cfg.snowballThrowSpeed = 1.0f;
    cfg.snowballCooldownMs = 400;
    cfg.snowballArmTimeoutSec = 10;
    sim.applyConfig(cfg);

    WindowSurfaceInfo win;
    win.id = QStringLiteral("crater-hassnow-win");
    win.rect = QRectF(400.0, 300.0, 24.0, 100.0);
    win.stackingOrder = 1;
    sim.setWindowsGlobal({win});
    QVERIFY(sim.surfaces().size() >= 2);
    const int windowBins = static_cast<int>(sim.surfaces()[1].heights.size());
    QVERIFY(windowBins >= 2);
    QCOMPARE(sim.surfaces()[1].localY, 300.0f);
    const float localTop = sim.surfaces()[1].localY;
    std::vector<float> seed(static_cast<size_t>(windowBins), 0.015f);
    sim.syncGpuHeights(1, seed.data(), windowBins);
    QVERIFY(sim.surfaces()[1].hasSnow);

    SnowballLaunch launch;
    launch.valid = true;
    launch.x = 412.0f;
    launch.y = localTop - 100.0f;
    launch.vx = 0.0f;
    launch.vy = 0.0f;
    launch.radius = 48.0f;
    QVERIFY(sim.throwSnowball(launch));

    const GlobalSleighState sleigh{};
    constexpr float kDt = 1.0f / 120.0f;
    for (int i = 0; i < 600 && !sim.snowballs().empty(); ++i) {
        sim.stepGpuAux(kDt, sleigh);
    }
    QVERIFY2(sim.snowballs().empty(), "Snowball did not impact the window within budget");
    QVERIFY(sim.totalSnowballCraterMass() > 0.0f);
    bool anySnow = false;
    for (float h : sim.surfaces()[1].heights) {
        if (h > 0.01f) {
            anySnow = true;
            break;
        }
    }
    QVERIFY2(!anySnow, "Crater carve should leave every carved bin below the hasSnow threshold");
    QVERIFY2(!sim.surfaces()[1].hasSnow,
             "carveCrater must clear hasSnow when all snow was removed from the row");
}

void TestLinuxSnow::testComputeModeIcicleGateTreatsWindowAsSnowy()
{
    SnowConfig cfg;
    cfg.flakeDensity = 100;
    cfg.fallSpeed = 0.2f;
    cfg.windStrength = 0.0f;
    cfg.autoGustsEnabled = false;
    cfg.meltRate = 0.0f;
    cfg.mouseRepulsionForce = 0.0f;
    cfg.cursorAccumulationEnabled = false;
    cfg.cursorShoveEnabled = false;
    cfg.iciclesEnabled = true;
    cfg.windowIciclesEnabled = true;
    cfg.reindeerEnabled = false;
    cfg.windowSnowEnabled = true;
    cfg.windowShakeAvalanche = false;
    cfg.accumulationHeightLimit = 24.0f;

    auto makeSim = [&](bool computeMode) {
        auto sim = std::make_unique<SnowSimulation>();
        sim->setSeed(9292u);
        sim->resize(QRectF(0.0, 0.0, 1920.0, 1080.0));
        sim->applyConfig(cfg);
        sim->setComputeMode(computeMode);
        WindowSurfaceInfo win;
        win.id = QStringLiteral("icicle-gate-win");
        win.rect = QRectF(300.0, 240.0, 400.0, 200.0);
        win.stackingOrder = 1;
        sim->setWindowsGlobal({win});
        sim->clearAccumulation();
        return sim;
    };
    const GlobalSleighState sleigh{};
    auto gpuSim = makeSim(true);
    QVERIFY(!gpuSim->surfaces()[1].hasSnow);
    gpuSim->stepGpuAux(0.05f, sleigh);
    QVERIFY2(gpuSim->surfaces()[1].icicleGrowth > 0.0f,
             "Compute-mode icicle growth must treat windows as snowy even when CPU hasSnow is stale");

    auto cpuSim = makeSim(false);
    QVERIFY(!cpuSim->surfaces()[1].hasSnow);
    cpuSim->stepGpuAux(0.05f, sleigh);
    QVERIFY2(cpuSim->surfaces()[1].icicleGrowth <= 1e-6f,
             "CPU-mode icicle gate must remain dependent on hasSnow");
}

void TestLinuxSnow::testSnowballPointerCancelStateMachine()
{
    SnowballArmController controller;
    SnowballGestureConfig cfg;
    cfg.enabled = true;
    cfg.snowballScale = 1.25f;
    cfg.throwSpeed = 1.4f;
    cfg.cooldownMs = 500.0f;
    cfg.armTimeoutSec = 20.0f;
    controller.setConfig(cfg);
    QVERIFY(controller.arm());

    // Cancel clears the pressed state without disarming, launching or consuming cooldown.
    QVERIFY(controller.pointerPress(300.0f, 300.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.isPressed());
    controller.pointerCancel();
    QVERIFY(!controller.isPressed());
    QVERIFY(controller.isArmed());
    QVERIFY(controller.acceptsInput());
    QCOMPARE(controller.launchCount(), 0);
    QCOMPARE(controller.cooldownRemaining(), 0.0f);

    // Post-cancel moves and releases are rejected and cannot resurrect a launch.
    QVERIFY(!controller.pointerMove(360.0f, 280.0f));
    SnowballLaunch cancelledLaunch;
    QVERIFY(!controller.pointerRelease(420.0f, 260.0f, &cancelledLaunch));
    QVERIFY(!cancelledLaunch.valid);
    QCOMPARE(controller.launchCount(), 0);

    // Cancelling when nothing is pressed is a harmless no-op.
    controller.pointerCancel();
    QVERIFY(!controller.isPressed());
    QVERIFY(controller.isArmed());

    // A fresh gesture after cancel launches normally.
    QVERIFY(controller.pointerPress(300.0f, 300.0f, 1920.0f, 1080.0f));
    QVERIFY(controller.pointerMove(400.0f, 250.0f));
    SnowballLaunch launch;
    QVERIFY(controller.pointerRelease(460.0f, 220.0f, &launch));
    QVERIFY(launch.valid);
    QCOMPARE(controller.launchCount(), 1);
    QVERIFY(controller.cooldownRemaining() > 0.0f);

    // Cancel during cooldown clears pressed state but leaves the cooldown intact.
    const float cooldownBefore = controller.cooldownRemaining();
    QVERIFY(controller.pointerPress(500.0f, 500.0f, 1920.0f, 1080.0f));
    controller.pointerCancel();
    QVERIFY(!controller.isPressed());
    QCOMPARE(controller.cooldownRemaining(), cooldownBefore);
    QCOMPARE(controller.launchCount(), 1);
}

void TestLinuxSnow::testSnowballPreviewArcParityAndWind()
{
    // Preview helper must use the exact same SnowballPhysics::integrate step (with wind) as
    // live snowballs, and carry the launch radius through every sample.
    constexpr float kStartX = 120.0f;
    constexpr float kStartY = 300.0f;
    constexpr float kVx = 520.0f;
    constexpr float kVy = -640.0f;
    constexpr float kRadius = 18.0f;
    constexpr float kWindX = 210.0f;
    constexpr int kSamples = 6;
    constexpr float kIntervalSec = 0.042f;

    std::array<SnowballPhysics::SnowballPreviewPoint, kSamples> points{};
    const int written = SnowballPhysics::simulatePreviewArc(
        kStartX, kStartY, kVx, kVy, kRadius, kWindX, kSamples, kIntervalSec, points.data());
    QCOMPARE(written, kSamples);

    Snowball reference;
    reference.x = kStartX;
    reference.y = kStartY;
    reference.vx = kVx;
    reference.vy = kVy;
    reference.radius = kRadius;
    constexpr float kSubstep = 1.0f / 240.0f;
    float simulated = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float target = static_cast<float>(i + 1) * kIntervalSec;
        while (simulated < target - 1e-6f) {
            const float step = std::min(kSubstep, target - simulated);
            SnowballPhysics::integrate(reference, step, kWindX);
            simulated += step;
        }
        QVERIFY(std::abs(points[static_cast<size_t>(i)].x - reference.x) < 1e-3f);
        QVERIFY(std::abs(points[static_cast<size_t>(i)].y - reference.y) < 1e-3f);
        QCOMPARE(points[static_cast<size_t>(i)].radius, kRadius);
    }

    // Wind changes the horizontal arc and couples through the integrator.
    std::array<SnowballPhysics::SnowballPreviewPoint, kSamples> windFree{};
    QCOMPARE(SnowballPhysics::simulatePreviewArc(
                 kStartX, kStartY, kVx, kVy, kRadius, 0.0f, kSamples, kIntervalSec,
                 windFree.data()),
             kSamples);
    const auto &lastWind = points[kSamples - 1];
    const auto &lastCalm = windFree[kSamples - 1];
    QVERIFY2(lastWind.x > lastCalm.x + 1.0f,
             "positive wind must push the preview arc right of the wind-free arc");
    QVERIFY2(std::abs(lastWind.y - lastCalm.y) < 1e-3f,
             "horizontal wind must not alter vertical ballistic motion");
    // Compare against a second manual integration with different radius: trajectory is
    // independent of radius while the radius field is preserved.
    std::array<SnowballPhysics::SnowballPreviewPoint, kSamples> bigRadius{};
    QCOMPARE(SnowballPhysics::simulatePreviewArc(
                 kStartX, kStartY, kVx, kVy, kRadius * 2.0f, kWindX, kSamples, kIntervalSec,
                 bigRadius.data()),
             kSamples);
    for (int i = 0; i < kSamples; ++i) {
        QVERIFY(std::abs(bigRadius[static_cast<size_t>(i)].x -
                         points[static_cast<size_t>(i)].x) < 1e-4f);
        QVERIFY(std::abs(bigRadius[static_cast<size_t>(i)].y -
                         points[static_cast<size_t>(i)].y) < 1e-4f);
        QCOMPARE(bigRadius[static_cast<size_t>(i)].radius, kRadius * 2.0f);
    }

    // Non-positive sample interval falls back to the documented 42 ms default.
    std::array<SnowballPhysics::SnowballPreviewPoint, kSamples> fallback{};
    QCOMPARE(SnowballPhysics::simulatePreviewArc(kStartX, kStartY, kVx, kVy, kRadius, kWindX,
                                                 kSamples, 0.0f, fallback.data()),
             kSamples);
    for (int i = 0; i < kSamples; ++i) {
        QVERIFY(std::abs(fallback[static_cast<size_t>(i)].x -
                         points[static_cast<size_t>(i)].x) < 1e-4f);
        QVERIFY(std::abs(fallback[static_cast<size_t>(i)].y -
                         points[static_cast<size_t>(i)].y) < 1e-4f);
    }

    // Invalid inputs are rejected without writing samples.
    QCOMPARE(SnowballPhysics::simulatePreviewArc(kStartX, kStartY, kVx, kVy, kRadius, kWindX,
                                                 kSamples, kIntervalSec, nullptr),
             0);
    QCOMPARE(SnowballPhysics::simulatePreviewArc(kStartX, kStartY, kVx, kVy, kRadius, kWindX,
                                                 0, kIntervalSec, points.data()),
             0);
    QCOMPARE(SnowballPhysics::simulatePreviewArc(
                 std::numeric_limits<float>::quiet_NaN(), kStartY, kVx, kVy, kRadius, kWindX,
                 kSamples, kIntervalSec, points.data()),
             0);
    QCOMPARE(SnowballPhysics::simulatePreviewArc(kStartX, kStartY, kVx, kVy, kRadius,
                                                 std::numeric_limits<float>::infinity(),
                                                 kSamples, kIntervalSec, points.data()),
             0);
}

void TestLinuxSnow::testShaderProgramsCompileAndRender()
{
    // GL 3.3 Core render-path smoke test: compile/link the exact vertex+fragment
    // program pairs built by OverlayWindow::initializeGL(), verify critical uniforms
    // resolve, then execute each pass into one offscreen RGBA8 FBO.
    OffscreenRenderGl gl;
    if (!gl.init()) {
        REQUIRE_RENDER_GL_OR_SKIP(gl.requiredFailure());
    }
    RenderGlObjectGuard resources;
    resources.gl = &gl;

    constexpr int kFbWidth = 512;
    constexpr int kFbHeight = 256;
    constexpr GLenum kGlFramebuffer = 0x8D40;
    constexpr GLenum kGlFramebufferComplete = 0x8CD5;
    constexpr GLenum kGlColorAttachment0 = 0x8CE0;
    constexpr GLenum kGlTexture2D = 0x0DE1;
    constexpr GLenum kGlTextureMinFilter = 0x2801;
    constexpr GLenum kGlTextureMagFilter = 0x2800;
    constexpr GLenum kGlTextureWrapS = 0x2802;
    constexpr GLenum kGlTextureWrapT = 0x2803;
    constexpr GLint kGlNearest = 0x2600;
    constexpr GLint kGlClampToEdge = 0x812F;
    constexpr GLint kGlRgba8 = 0x8058;
    constexpr GLint kGlRg32f = 0x8230;
    constexpr GLenum kGlRgba = 0x1908;
    constexpr GLenum kGlRg = 0x8227;
    constexpr GLenum kGlUnsignedByte = 0x1401;
    constexpr GLenum kGlFloat = 0x1406;
    constexpr GLenum kGlArrayBuffer = 0x8892;
    constexpr GLenum kGlStaticDraw = 0x88E4;
    constexpr GLenum kGlTriangles = 0x0004;
    constexpr GLenum kGlColorBufferBit = 0x00004000;
    constexpr GLenum kGlDepthTest = 0x0B71;
    constexpr GLenum kGlCullFace = 0x0B44;
    constexpr GLenum kGlBlend = 0x0BE2;
    constexpr GLenum kGlNoError = 0;
    constexpr GLboolean kGlFalse = 0;

    auto configureTexture = [&](GLuint texture) {
        gl.pBindTexture(kGlTexture2D, texture);
        gl.pTexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlNearest);
        gl.pTexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlNearest);
        gl.pTexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
        gl.pTexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
    };

    // Color-only 512x256 RGBA8 FBO. No depth attachment is needed: the app's GL 3.3
    // render path disables depth test and requests a 0-bit depth/stencil surface.
    GLuint fbo = 0;
    gl.pGenFramebuffers(1, &fbo);
    resources.fbos.push_back(fbo);
    GLuint colorTexture = 0;
    gl.pGenTextures(1, &colorTexture);
    resources.textures.push_back(colorTexture);
    configureTexture(colorTexture);
    gl.pTexImage2D(kGlTexture2D, 0, kGlRgba8, kFbWidth, kFbHeight, 0, kGlRgba,
                   kGlUnsignedByte, nullptr);
    gl.pBindFramebuffer(kGlFramebuffer, fbo);
    gl.pFramebufferTexture2D(kGlFramebuffer, kGlColorAttachment0, kGlTexture2D,
                             colorTexture, 0);
    QCOMPARE(gl.pCheckFramebufferStatus(kGlFramebuffer), kGlFramebufferComplete);

    // Opaque white 4x4 sampler input for the sprite pass.
    GLuint whiteTexture = 0;
    gl.pGenTextures(1, &whiteTexture);
    resources.textures.push_back(whiteTexture);
    configureTexture(whiteTexture);
    std::array<unsigned char, 4 * 4 * 4> whitePixels{};
    whitePixels.fill(255);
    gl.pTexImage2D(kGlTexture2D, 0, kGlRgba8, 4, 4, 0, kGlRgba, kGlUnsignedByte,
                   whitePixels.data());

    // Height/visibility RG32F input for accumulation: 8px of visible snow everywhere.
    GLuint heightTexture = 0;
    gl.pGenTextures(1, &heightTexture);
    resources.textures.push_back(heightTexture);
    configureTexture(heightTexture);
    std::array<float, 4 * 4 * 2> heightPixels{};
    for (size_t i = 0; i < 16; ++i) {
        heightPixels[i * 2] = 8.0f;
        heightPixels[i * 2 + 1] = 1.0f;
    }
    gl.pTexImage2D(kGlTexture2D, 0, kGlRg32f, 4, 4, 0, kGlRg, kGlFloat,
                   heightPixels.data());
    gl.pBindTexture(kGlTexture2D, 0);
    gl.pBindFramebuffer(kGlFramebuffer, 0);
    QCOMPARE(gl.pGetError(), kGlNoError);

    struct ProgramSpec {
        const char *name;
        const char *vertFile;
        const char *fragFile;
        const char *criticalUniforms[5];
        bool checkNonBlack;
    };
    // Pairings mirror OverlayWindow::initializeGL() exactly.
    const std::array<ProgramSpec, 8> programSpecs = {{
        {"snow", "snow.vert", "snow.frag",
         {"uViewportSize", "uHasTexture", "uFlakeStyle", "uSpriteCount", "uBrightness"},
         true},
        {"accumulation", "accumulation.vert", "accumulation.frag",
         {"uViewportSize", "uHeightTex", "uBandHeight", "uBottomPad", "uBrightness"},
         true},
        {"sprite", "sprite.vert", "sprite.frag",
         {"uViewportSize", "uPos", "uSize", "uSpriteTex", "uFrameCount"}, true},
        {"lights", "sprite.vert", "lights.frag",
         {"uViewportSize", "uPos", "uSize", "uStripSize", "uLightsTheme"}, true},
        {"tree", "sprite.vert", "tree.frag",
         {"uViewportSize", "uPos", "uSize", "uRenderPass", "uHasTreeTex"}, true},
        {"frost", "sprite.vert", "frost.frag",
         {"uViewportSize", "uPos", "uSize", "uOpacity", "uTime"}, false},
        {"icicles", "sprite.vert", "icicles.frag",
         {"uViewportSize", "uPos", "uSize", "uStripSize", "uGrowth"}, false},
        {"gift", "sprite.vert", "gift.frag",
         {"uViewportSize", "uPos", "uSize", "uStyle", "uLandProgress"}, true},
    }};

    std::array<GLuint, 8> programs{};
    for (size_t i = 0; i < programSpecs.size(); ++i) {
        const ProgramSpec &spec = programSpecs[i];
        QByteArray error;
        const GLuint program = gl.compileProgramFile(resolveShaderPath(spec.vertFile),
                                                     resolveShaderPath(spec.fragFile), error);
        QVERIFY2(program != 0,
                 qPrintable(QStringLiteral("%1 (%2 + %3): %4")
                                .arg(QLatin1String(spec.name))
                                .arg(QLatin1String(spec.vertFile))
                                .arg(QLatin1String(spec.fragFile))
                                .arg(QString::fromUtf8(error))));
        programs[i] = program;
        resources.programs.push_back(program);

        for (const char *uniformName : spec.criticalUniforms) {
            const GLint location = gl.pGetUniformLocation(program, uniformName);
            QVERIFY2(location >= 0,
                     qPrintable(QStringLiteral("%1 program did not resolve critical uniform %2")
                                    .arg(QLatin1String(spec.name))
                                    .arg(QLatin1String(uniformName))));
        }
    }
    QCOMPARE(gl.pGetError(), kGlNoError);

    const std::array<float, 12> kQuadVertices = {
        -0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f,
         0.5f, -0.5f, 0.5f,  0.5f, -0.5f, 0.5f,
    };

    auto buildInterleavedVao = [&](const std::vector<float> &vertexData,
                                   const std::vector<int> &attribComponents) -> GLuint {
        int strideFloats = 0;
        for (int components : attribComponents) {
            strideFloats += components;
        }
        GLuint vao = 0;
        gl.pGenVertexArrays(1, &vao);
        resources.vaos.push_back(vao);
        GLuint vbo = 0;
        gl.pGenBuffers(1, &vbo);
        resources.buffers.push_back(vbo);
        gl.pBindVertexArray(vao);
        gl.pBindBuffer(kGlArrayBuffer, vbo);
        gl.pBufferData(kGlArrayBuffer,
                       static_cast<GLsizeiptr>(vertexData.size() * sizeof(float)),
                       vertexData.data(), kGlStaticDraw);
        int offsetFloats = 0;
        for (size_t attr = 0; attr < attribComponents.size(); ++attr) {
            gl.pEnableVertexAttribArray(static_cast<GLuint>(attr));
            gl.pVertexAttribPointer(
                static_cast<GLuint>(attr), attribComponents[attr], kGlFloat, kGlFalse,
                strideFloats * static_cast<GLsizei>(sizeof(float)),
                reinterpret_cast<const void *>(static_cast<std::uintptr_t>(offsetFloats) *
                                               sizeof(float)));
            offsetFloats += attribComponents[attr];
        }
        gl.pBindVertexArray(0);
        gl.pBindBuffer(kGlArrayBuffer, 0);
        return vao;
    };

    const std::vector<float> quadData(kQuadVertices.begin(), kQuadVertices.end());
    const GLuint simpleVao = buildInterleavedVao(quadData, {2});

    // Snow instance layout: aQuad(2) + aPosSizeRot(4) + aStyle(4).
    std::vector<float> snowData;
    snowData.reserve(6 * 10);
    for (size_t v = 0; v < 6; ++v) {
        snowData.push_back(kQuadVertices[v * 2]);
        snowData.push_back(kQuadVertices[v * 2 + 1]);
        snowData.insert(snowData.end(), {256.0f, 128.0f, 200.0f, 0.0f,
                                         1.0f, 0.3f, 0.0f, 0.5f});
    }
    const GLuint snowVao = buildInterleavedVao(snowData, {2, 4, 4});

    // Accumulation instance layout: aQuad(2) + aSurfaceRect(4) + aUvMeta(4) + aCornerMeta(4).
    std::vector<float> accumulationData;
    accumulationData.reserve(6 * 14);
    for (size_t v = 0; v < 6; ++v) {
        accumulationData.push_back(kQuadVertices[v * 2]);
        accumulationData.push_back(kQuadVertices[v * 2 + 1]);
        accumulationData.insert(accumulationData.end(),
                                {0.0f, 0.0f, 512.0f, 256.0f,
                                 0.5f, 0.0f, 1.0f, 512.0f,
                                 0.0f, 0.0f, 0.0f, 0.0f});
    }
    const GLuint accumulationVao = buildInterleavedVao(accumulationData, {2, 4, 4, 4});

    auto set1i = [&](GLuint program, const char *name, GLint value) {
        const GLint loc = gl.pGetUniformLocation(program, name);
        if (loc >= 0) {
            gl.pUniform1i(loc, value);
        }
    };
    auto set1f = [&](GLuint program, const char *name, GLfloat value) {
        const GLint loc = gl.pGetUniformLocation(program, name);
        if (loc >= 0) {
            gl.pUniform1f(loc, value);
        }
    };
    auto set2f = [&](GLuint program, const char *name, GLfloat x, GLfloat y) {
        const GLint loc = gl.pGetUniformLocation(program, name);
        if (loc >= 0) {
            gl.pUniform2f(loc, x, y);
        }
    };
    auto set3f = [&](GLuint program, const char *name, GLfloat x, GLfloat y, GLfloat z) {
        const GLint loc = gl.pGetUniformLocation(program, name);
        if (loc >= 0) {
            gl.pUniform3f(loc, x, y, z);
        }
    };
    auto set4f = [&](GLuint program, const char *name, GLfloat x, GLfloat y, GLfloat z,
                     GLfloat w) {
        const GLint loc = gl.pGetUniformLocation(program, name);
        if (loc >= 0) {
            gl.pUniform4f(loc, x, y, z, w);
        }
    };
    auto setSpriteQuad = [&](GLuint program, GLfloat posX, GLfloat posY, GLfloat width,
                             GLfloat height) {
        set2f(program, "uViewportSize", 512.0f, 256.0f);
        set2f(program, "uPos", posX, posY);
        set2f(program, "uSize", width, height);
        set1f(program, "uRotation", 0.0f);
        set1f(program, "uFlipX", 1.0f);
    };

    for (size_t i = 0; i < programSpecs.size(); ++i) {
        const ProgramSpec &spec = programSpecs[i];
        const GLuint program = programs[i];
        const QString programName = QString::fromLatin1(spec.name);

        gl.pBindFramebuffer(kGlFramebuffer, fbo);
        gl.pViewport(0, 0, kFbWidth, kFbHeight);
        gl.pDisable(kGlDepthTest);
        gl.pDisable(kGlCullFace);
        gl.pDisable(kGlBlend);
        gl.pClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        gl.pClear(kGlColorBufferBit);
        gl.pUseProgram(program);

        GLuint vao = simpleVao;
        if (programName == QLatin1String("snow")) {
            set2f(program, "uViewportSize", 512.0f, 256.0f);
            set1f(program, "uBrightness", 1.0f);
            set1i(program, "uHasTexture", 0);
            set1i(program, "uFlakeStyle", 0);
            set1f(program, "uSpriteCount", 1.0f);
            set1f(program, "uSpriteAspect", 1.0f);
            set2f(program, "uDepthRange", 0.0f, 1.0f);
            set1i(program, "uSnowTex", 0);
            vao = snowVao;
        } else if (programName == QLatin1String("accumulation")) {
            set2f(program, "uViewportSize", 512.0f, 256.0f);
            set1f(program, "uBandHeight", 12.0f);
            set1f(program, "uBottomPad", 0.5f);
            set1f(program, "uBrightness", 1.0f);
            set1f(program, "uTime", 0.0f);
            set1i(program, "uHeightTex", 0);
            gl.pBindTexture(kGlTexture2D, heightTexture);
            vao = accumulationVao;
        } else if (programName == QLatin1String("sprite")) {
            setSpriteQuad(program, 256.0f, 128.0f, 200.0f, 200.0f);
            set1f(program, "uAlpha", 1.0f);
            set1f(program, "uTime", 0.0f);
            set1f(program, "uBrightness", 1.0f);
            set1i(program, "uFrameCount", 1);
            set1i(program, "uSpriteTex", 0);
            gl.pBindTexture(kGlTexture2D, whiteTexture);
        } else if (programName == QLatin1String("lights")) {
            // A 38px strip at vUv.y=0.5 maps to px.y=19, below the garland wire
            // (garlandY ~3..9px). Shift the strip up so the garland crosses the
            // FBO center 8x8 readback region.
            setSpriteQuad(program, 256.0f, 139.0f, 512.0f, 38.0f);
            set1i(program, "uHasLightsTex", 0);
            set1i(program, "uRenderPass", 0);
            set1i(program, "uLightsTheme", 0);
            set1i(program, "uLightsPattern", 2);
            set3f(program, "uAccentColor", 0.2f, 0.6f, 1.0f);
            set1f(program, "uBrightness", 1.0f);
            set1i(program, "uLightsTex", 0);
            set2f(program, "uStripSize", 512.0f, 38.0f);
            set1f(program, "uTileWidth", 512.0f);
            set1f(program, "uOriginPx", 0.0f);
            set4f(program, "uGarlandClip", 0.0f, 0.0f, 0.0f, 0.0f);
            set1f(program, "uTime", 0.0f);
            set1f(program, "uTwinkleSpeed", 1.0f);
            set1f(program, "uWindBias", 0.0f);
            set1f(program, "uAudioLevel", 0.0f);
            set1f(program, "uAudioBass", 0.0f);
        } else if (programName == QLatin1String("tree")) {
            setSpriteQuad(program, 256.0f, 128.0f, 256.0f, 256.0f);
            set1i(program, "uHasTreeTex", 0);
            set1i(program, "uRenderPass", 0);
            set1i(program, "uUseAccent", 0);
            set3f(program, "uAccentColor", 0.2f, 0.6f, 1.0f);
            set1f(program, "uBrightness", 1.0f);
            set1f(program, "uWindBias", 0.0f);
            set1i(program, "uTreeTex", 0);
            set1f(program, "uTime", 0.0f);
            set1f(program, "uTwinkleSpeed", 1.0f);
        } else if (programName == QLatin1String("frost")) {
            setSpriteQuad(program, 256.0f, 128.0f, 256.0f, 256.0f);
            set1f(program, "uOpacity", 0.6f);
            set1f(program, "uTime", 0.0f);
        } else if (programName == QLatin1String("icicles")) {
            setSpriteQuad(program, 256.0f, 19.0f, 512.0f, 38.0f);
            set2f(program, "uStripSize", 512.0f, 38.0f);
            set1f(program, "uGrowth", 0.6f);
            set1f(program, "uOriginPx", 0.0f);
            set1f(program, "uWindowWidth", 512.0f);
            set1f(program, "uEdgeInsetPx", 0.0f);
            set1f(program, "uSeed", 1.25f);
            set1f(program, "uTime", 0.0f);
            set1f(program, "uBrightness", 1.0f);
            set1f(program, "uWindBias", 0.0f);
            set1f(program, "uMeltBoost", 0.0f);
        } else if (programName == QLatin1String("gift")) {
            // Shift the gift quad up so its box center (vUv 0.5, 0.725) lands on the
            // FBO center readback block.
            setSpriteQuad(program, 256.0f, 83.0f, 200.0f, 200.0f);
            set1i(program, "uStyle", 0);
            set1i(program, "uRibbonStyle", 0);
            set1i(program, "uChuteStyle", 0);
            set1i(program, "uChuteColor", 0);
            set1f(program, "uAlpha", 1.0f);
            set1f(program, "uLandProgress", 0.0f);
            set1f(program, "uBrightness", 1.0f);
            set1f(program, "uTime", 0.0f);
            set1f(program, "uOpenPulse", 0.0f);
            set1f(program, "uHover", 0.0f);
        }

        gl.pBindVertexArray(vao);
        gl.pDrawArrays(kGlTriangles, 0, 6);
        gl.pBindVertexArray(0);
        gl.pBindTexture(kGlTexture2D, 0);
        gl.pUseProgram(0);

        const GLenum error = gl.pGetError();
        QVERIFY2(error == kGlNoError,
                 qPrintable(QStringLiteral("%1 render pass raised GL error 0x%2")
                                .arg(programName)
                                .arg(static_cast<unsigned int>(error), 0, 16)));

        // frost and icicles may legitimately render nothing for minimal inputs
        // (frost needs corner-anchored degenerate UVs/opacity; icicles depend on
        // strip growth/seed masks), so they assert link+uniforms+GL_NO_ERROR only.
        if (spec.checkNonBlack) {
            std::array<unsigned char, 8 * 8 * 4> pixels{};
            gl.pReadPixels(kFbWidth / 2 - 4, kFbHeight / 2 - 4, 8, 8, kGlRgba,
                           kGlUnsignedByte, pixels.data());
            bool anyChannel = false;
            for (unsigned char channel : pixels) {
                if (channel > 0) {
                    anyChannel = true;
                    break;
                }
            }
            QVERIFY2(anyChannel,
                     qPrintable(QStringLiteral("%1 pass rendered an entirely black center 8x8 region")
                                    .arg(programName)));
        }
    }

    gl.pBindFramebuffer(kGlFramebuffer, 0);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestLinuxSnow tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_snow.moc"
