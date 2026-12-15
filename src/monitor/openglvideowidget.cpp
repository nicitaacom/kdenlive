/*
    SPDX-FileCopyrightText: 2023 Meltytech, LLC
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "openglvideowidget.h"
#include "core.h"
#include "profiles/profilemodel.hpp"

#if QT_CONFIG(opengles2)
#include <QOpenGLFunctions_ES2>
#else
#include <QOpenGLFunctions_1_1>
#include <QOpenGLFunctions_3_2_Core>
#endif
#include <QOpenGLVersionFunctionsFactory>
#include <array>

#ifdef QT_NO_DEBUG
#define check_error(fn)                                                                                                                                        \
    {                                                                                                                                                          \
    }
#else
#define check_error(fn)                                                                                                                                        \
    {                                                                                                                                                          \
        int err = fn->glGetError();                                                                                                                            \
        if (err != GL_NO_ERROR) {                                                                                                                              \
            qDebug() << "GL error" << Qt::hex << err << Qt::dec << "at" << __FILE__ << ":" << __LINE__;                                                        \
        }                                                                                                                                                      \
    }
#endif

OpenGLVideoWidget::OpenGLVideoWidget(int id, QObject *parent)
    : VideoWidget{id, parent}
{
}

OpenGLVideoWidget::~OpenGLVideoWidget()
{
    // The widget can be closed before its scene graph is invalidated.
    if (m_quickContext && m_quickContext->thread() == QThread::currentThread() && !QOpenGLContext::currentContext()) {
        QOffscreenSurface surface;
        surface.setFormat(m_quickContext->format());
        surface.create();
        if (surface.isValid() && m_quickContext->makeCurrent(&surface)) {
            releaseGraphicsResources();
            m_quickContext->doneCurrent();
            return;
        }
    }
    releaseGraphicsResources();
}

void OpenGLVideoWidget::releaseGraphicsResources()
{
    auto *context = QOpenGLContext::currentContext();
    if (m_displayTexture.planes[0] && context && m_quickContext && QOpenGLContext::areSharing(context, m_quickContext)) {
        context->functions()->glDeleteTextures(3, m_displayTexture.planes);
    }
    m_displayTexture = {};
    m_fbo.reset();
    m_shader.reset();
}

void OpenGLVideoWidget::initialize()
{
    qDebug() << "begin";
    auto context = static_cast<QOpenGLContext *>(quickWindow()->rendererInterface()->getResource(quickWindow(), QSGRendererInterface::OpenGLContextResource));
    if (!context || !context->isValid()) {
        return;
    }
    // Texture names and the last uploaded frame are specific to this scene graph.
    releaseGraphicsResources();
    m_quickContext = context;
    connect(quickWindow(), &QQuickWindow::sceneGraphInvalidated, this, &OpenGLVideoWidget::releaseGraphicsResources,
            Qt::ConnectionType(Qt::DirectConnection | Qt::UniqueConnection));

    initializeOpenGLFunctions();
    qDebug() << "OpenGL vendor" << QString::fromUtf8((const char *)glGetString(GL_VENDOR));
    qDebug() << "OpenGL renderer" << QString::fromUtf8((const char *)glGetString(GL_RENDERER));
    qDebug() << "OpenGL threaded?" << context->supportsThreadedOpenGL();
    qDebug() << "OpenGL ES?" << context->isOpenGLES();
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m_maxTextureSize);
    qDebug() << "OpenGL maximum texture size =" << m_maxTextureSize;
    GLint dims[2];
    glGetIntegerv(GL_MAX_VIEWPORT_DIMS, &dims[0]);
    qDebug() << "OpenGL maximum viewport size =" << dims[0] << "x" << dims[1];

    createShader();

    qDebug() << "end";
    VideoWidget::initialize();
}

void OpenGLVideoWidget::createShader()
{
    m_shader.reset(new QOpenGLShaderProgram);
    m_shader->addShaderFromSourceCode(QOpenGLShader::Vertex, "uniform highp mat4 projection;"
                                                             "uniform highp mat4 modelView;"
                                                             "attribute highp vec4 vertex;"
                                                             "attribute highp vec2 texCoord;"
                                                             "varying highp vec2 coordinates;"
                                                             "void main(void) {"
                                                             "  gl_Position = projection * modelView * vertex;"
                                                             "  coordinates = texCoord;"
                                                             "}");
    m_shader->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                      "uniform sampler2D Ytex, Utex, Vtex;"
                                      "uniform lowp int colorspace;"
                                      "varying highp vec2 coordinates;"
                                      "void main(void) {"
                                      "  mediump vec3 texel;"
                                      "  texel.r = texture2D(Ytex, coordinates).r -  16.0/255.0;" // Y
                                      "  texel.g = texture2D(Utex, coordinates).r - 128.0/255.0;" // U
                                      "  texel.b = texture2D(Vtex, coordinates).r - 128.0/255.0;" // V
                                      "  mediump mat3 coefficients;"
                                      "  if (colorspace == 601) {"
                                      "    coefficients = mat3("
                                      "      1.1643,  1.1643,  1.1643," // column 1
                                      "      0.0,    -0.39173, 2.017,"  // column 2
                                      "      1.5958, -0.8129,  0.0);"   // column 3
                                      "  } else {"                      // ITU-R 709
                                      "    coefficients = mat3("
                                      "      1.1643, 1.1643, 1.1643," // column 1
                                      "      0.0,   -0.213,  2.112,"  // column 2
                                      "      1.793, -0.533,  0.0);"   // column 3
                                      "  }"
                                      "  gl_FragColor = vec4(coefficients * texel, 1.0);"
                                      "}");
    m_shader->link();
    m_textureLocation[0] = m_shader->uniformLocation("Ytex");
    m_textureLocation[1] = m_shader->uniformLocation("Utex");
    m_textureLocation[2] = m_shader->uniformLocation("Vtex");
    m_colorspaceLocation = m_shader->uniformLocation("colorspace");
    m_projectionLocation = m_shader->uniformLocation("projection");
    m_modelViewLocation = m_shader->uniformLocation("modelView");
    m_vertexLocation = m_shader->attributeLocation("vertex");
    m_texCoordLocation = m_shader->attributeLocation("texCoord");
}

bool OpenGLVideoWidget::VideoTextures::update(QOpenGLContext *context, const SharedFrame &frame, bool nearestNeighbor)
{
    if (!frame.is_valid()) {
        return false;
    }
    // QML also repaints when a guide, handle or playback control changes.
    // Only upload new pixel data, including edits made at a paused playhead.
    const bool newFrame = !uploaded.sharesFrameWith(frame);
    const bool setFilter = !planes[0] || nearest != nearestNeighbor;
    if (!newFrame && !setFilter) {
        return true;
    }

    const QSize nextSize(frame.get_image_width(), frame.get_image_height());
    const uint8_t *image = newFrame ? frame.get_image(mlt_image_yuv420p) : nullptr;
    if (newFrame && (!image || nextSize.width() < 2 || nextSize.height() < 2)) {
        return false;
    }
    QOpenGLFunctions *f = context->functions();
    const bool create = !planes[0];
    if (create) {
        f->glGenTextures(3, planes);
        check_error(f);
    }
    const int interpolation = nearestNeighbor ? GL_NEAREST : GL_LINEAR;
    // Chroma rows can be narrower than the default four-byte alignment.
    f->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (int plane = 0; plane < 3; ++plane) {
        f->glBindTexture(GL_TEXTURE_2D, planes[plane]);
        if (create) {
            f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        if (setFilter) {
            f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, interpolation);
            f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, interpolation);
        }
        if (newFrame) {
            const int width = plane == 0 ? nextSize.width() : nextSize.width() / 2;
            const int height = plane == 0 ? nextSize.height() : nextSize.height() / 2;
            if (create || size != nextSize) {
                f->glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, width, height, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, image);
            } else {
                f->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_LUMINANCE, GL_UNSIGNED_BYTE, image);
            }
            image += qsizetype(width) * height;
        }
        check_error(f);
    }
    f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    nearest = nearestNeighbor;
    size = nextSize;
    uploaded = frame;
    return true;
}

void OpenGLVideoWidget::renderVideo()
{
    auto context = static_cast<QOpenGLContext *>(quickWindow()->rendererInterface()->getResource(quickWindow(), QSGRendererInterface::OpenGLContextResource));
    if (!context || !context->isValid() || context != m_quickContext || !m_shader) {
        return;
    }
#ifndef QT_NO_DEBUG
    QOpenGLFunctions *f = context->functions();
#endif
    const auto frame = displayFrame();
    if (!frame.is_valid() || m_rect.isEmpty() || size().isEmpty()) {
        return;
    }
    quickWindow()->beginExternalCommands();
    if (!m_displayTexture.update(context, frame, m_nearestNeighborInterpolation)) {
        quickWindow()->endExternalCommands();
        return;
    }
    float width = this->width() * devicePixelRatioF();
    float height = this->height() * devicePixelRatioF();

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glViewport(0, qRound(m_displayRulerHeight * devicePixelRatioF() * 0.5), int(width), int(height));
    check_error(f);

    // Bind textures.
    for (int i = 0; i < 3; ++i) {
        if (m_displayTexture.planes[i]) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, m_displayTexture.planes[i]);
            check_error(f);
        }
    }

    // Init shader program.
    m_shader->bind();
    m_shader->setUniformValue(m_textureLocation[0], 0);
    m_shader->setUniformValue(m_textureLocation[1], 1);
    m_shader->setUniformValue(m_textureLocation[2], 2);
    m_shader->setUniformValue(m_colorspaceLocation, pCore->getCurrentProfile()->colorspace());
    check_error(f);

    // Setup an orthographic projection.
    QMatrix4x4 projection;
    projection.scale(2.0f / width, 2.0f / height);
    m_shader->setUniformValue(m_projectionLocation, projection);
    check_error(f);

    // Set model view.
    QMatrix4x4 modelView;
    if (!m_monitorOffset.isNull()) {
        modelView.translate(m_monitorOffset.x() * devicePixelRatioF(), -m_monitorOffset.y() * devicePixelRatioF());
    }
    if (m_rect.width() > 0.0 && zoom() > 0.0) {
        if (offset().x() || offset().y()) modelView.translate(-offset().x() * devicePixelRatioF(), offset().y() * devicePixelRatioF());
        modelView.scale(zoom(), zoom());
    }
    m_shader->setUniformValue(m_modelViewLocation, modelView);
    check_error(f);

    // Provide vertices of triangle strip.
    width = m_rect.width() * devicePixelRatioF();
    height = m_rect.height() * devicePixelRatioF();
    const std::array<QVector2D, 4> vertices{
        QVector2D(-width / 2, -height / 2), QVector2D(-width / 2, height / 2), QVector2D(width / 2, -height / 2), QVector2D(width / 2, height / 2)};
    m_shader->enableAttributeArray(m_vertexLocation);
    check_error(f);
    m_shader->setAttributeArray(m_vertexLocation, vertices.data());
    check_error(f);

    // Provide texture coordinates.
    static const std::array<QVector2D, 4> texCoord{QVector2D(0, 1), QVector2D(0, 0), QVector2D(1, 1), QVector2D(1, 0)};
    m_shader->enableAttributeArray(m_texCoordLocation);
    check_error(f);
    m_shader->setAttributeArray(m_texCoordLocation, texCoord.data());
    check_error(f);

    // Render
    glDrawArrays(GL_TRIANGLE_STRIP, 0, vertices.size());
    check_error(f);

    if (m_sendFrame && m_analyseSem.tryAcquire(1)) {
        // Render RGB frame for analysis
        if (!qFuzzyCompare(m_zoom, 1.0f)) {
            // Disable monitor zoom to render frame
            modelView = QMatrix4x4();
            m_shader->setUniformValue(m_modelViewLocation, modelView);
        }
        if ((m_fbo == nullptr) || m_fbo->size() != m_profileSize) {
            QOpenGLFramebufferObjectFormat fmt;
            fmt.setSamples(1);
            m_fbo = std::make_unique<QOpenGLFramebufferObject>(m_profileSize.width(), m_profileSize.height(), fmt);
        }
        m_fbo->bind();
        glViewport(0, 0, m_profileSize.width(), m_profileSize.height());

        QMatrix4x4 projection2;
        projection2.scale(2.0f / width, 2.0f / height);
        m_shader->setUniformValue(m_projectionLocation, projection2);

        glDrawArrays(GL_TRIANGLE_STRIP, 0, vertices.size());
        check_error(f);
        m_fbo->release();
        Q_EMIT analyseFrame(m_fbo->toImage());
        m_sendFrame = false;
    }

    // Cleanup
    m_shader->disableAttributeArray(m_vertexLocation);
    m_shader->disableAttributeArray(m_texCoordLocation);
    m_shader->release();
    for (int i = 0; i < 3; ++i) {
        if (m_displayTexture.planes[i]) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, 0);
            check_error(f);
        }
    }
    glActiveTexture(GL_TEXTURE0);
    check_error(f);

    quickWindow()->endExternalCommands();
    VideoWidget::renderVideo();
}

const QStringList OpenGLVideoWidget::getGPUInfo()
{
    if (!m_isInitialized) {
        return {};
    }
    return {QString::fromUtf8((const char *)glGetString(GL_VENDOR)), QString::fromUtf8((const char *)glGetString(GL_RENDERER))};
}
