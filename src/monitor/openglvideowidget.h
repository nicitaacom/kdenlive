/*
    SPDX-FileCopyrightText: 2023 Meltytech, LLC
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#include "videowidget.h"

#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QPointer>

class OpenGLVideoWidget : public VideoWidget, protected QOpenGLFunctions
{
    Q_OBJECT

public:
    explicit OpenGLVideoWidget(int id, QObject *parent = nullptr);
    virtual ~OpenGLVideoWidget();
    const QStringList getGPUInfo() override;

public Q_SLOTS:
    void initialize() override;
    void renderVideo() override;

private:
    void createShader();
    void releaseGraphicsResources();

    struct VideoTextures {
        GLuint planes[3]{};
        QSize size;
        bool nearest{false};
        SharedFrame uploaded;
        bool update(QOpenGLContext *context, const SharedFrame &frame, bool nearestNeighbor);
    };

    std::unique_ptr<QOpenGLShaderProgram> m_shader;
    GLint m_projectionLocation;
    GLint m_modelViewLocation;
    GLint m_vertexLocation;
    GLint m_texCoordLocation;
    GLint m_colorspaceLocation;
    GLint m_textureLocation[3];
    QPointer<QOpenGLContext> m_quickContext;
    std::unique_ptr<QOpenGLFramebufferObject> m_fbo;
    VideoTextures m_displayTexture;
};
