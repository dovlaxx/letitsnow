#pragma once

#include <QOpenGLShaderProgram>
#include <QString>
#include <qopengl.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// QOpenGLShaderProgram resolves uniform names with glGetUniformLocation() on
// every setUniformValue() call; cache resolved locations per program instance.
class CachedShaderProgram
{
public:
    bool addShaderFromSourceFile(QOpenGLShader::ShaderType type, const QString &fileName)
    {
        return m_program.addShaderFromSourceFile(type, fileName);
    }

    bool link()
    {
        m_locations.clear();
        return m_program.link();
    }

    QString log() const { return m_program.log(); }
    void bind() { m_program.bind(); }
    void release() { m_program.release(); }

    GLint uniformLocation(const char *name)
    {
        return location(name);
    }

    // Qt's QOpenGLShaderProgram::setUniformValue(int, GLuint) calls glUniform1i, which triggers GL_INVALID_OPERATION on uint uniforms
    void setUniformValue(const char *name, GLuint value) = delete;

    template <typename T>
    void setUniformValue(const char *name, const T &value)
    {
        const GLint loc = location(name);
        if (loc >= 0) {
            m_program.setUniformValue(loc, value);
        }
    }

private:
    GLint location(const char *name)
    {
        if (!name) {
            return -1;
        }
        const std::string_view key(name);
        for (const auto &[cachedName, loc] : m_locations) {
            if (cachedName == key) {
                return loc;
            }
        }
        const GLint loc = m_program.uniformLocation(name);
        m_locations.emplace_back(std::string(key), loc);
        return loc;
    }

    QOpenGLShaderProgram m_program;
    std::vector<std::pair<std::string, GLint>> m_locations;
};
