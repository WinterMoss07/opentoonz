

// TnzCore includes
#include "tgl.h"

// Qt includes
#include <QOpenGLFunctions_3_0>
#include <QCoreApplication>
#include <QThread>
#include <QDateTime>

#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLContext>
#include <QOffscreenSurface>

// STD includes
#include <algorithm>
#include <map>
#include <memory>

#include "stdfx/shadingcontext.h"

//*****************************************************************
//    Local Namespace stuff
//*****************************************************************

namespace {

typedef std::unique_ptr<QOpenGLContext> QOpenGLContextP;
typedef std::unique_ptr<QOpenGLFramebufferObject> QOpenGLFramebufferObjectP;
typedef std::unique_ptr<QOpenGLShaderProgram> QOpenGLShaderProgramP;

struct CompiledShader {
  QOpenGLShaderProgramP m_program;
  QDateTime m_lastModified;

public:
  CompiledShader() {}
  CompiledShader(const CompiledShader &) { assert(!m_program.get()); }
};

}  // namespace

//*****************************************************************
//    ShadingContext::Imp  definition
//*****************************************************************

struct ShadingContext::Imp {
  QOpenGLContextP m_context;        //!< OpenGL context.
  QOpenGLFramebufferObjectP m_fbo;  //!< Output buffer.
  QOffscreenSurface *m_surface;
  QOpenGLFunctions_3_0 *m_gl;

  std::map<QString,
           CompiledShader>
      m_shaderPrograms;  //!< Shader Programs stored in the context.
                         //!  \warning   Values have \p unique_ptr members.
public:
  Imp();

  static QSurfaceFormat format();

  void initMatrix(int lx, int ly);

private:
  // Not copyable
  Imp(const Imp &);
  Imp &operator=(const Imp &);
};

//--------------------------------------------------------

ShadingContext::Imp::Imp()
    : m_context(new QOpenGLContext()), m_surface(), m_gl() {}

//--------------------------------------------------------

QSurfaceFormat ShadingContext::Imp::format() {
  QSurfaceFormat fmt;

#ifdef MACOSX
  fmt.setVersion(3, 2);
  fmt.setProfile(QSurfaceFormat::CompatibilityProfile);
#endif

  return fmt;
}

//--------------------------------------------------------

void ShadingContext::Imp::initMatrix(int lx, int ly) {
  glViewport(0, 0, lx, ly);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  gluOrtho2D(0, lx, 0, ly);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
}

//*****************************************************************
//    ShadingContext  implementation
//*****************************************************************

ShadingContext::ShadingContext(QOffscreenSurface *surface) : m_imp(new Imp) {
  m_imp->m_surface = surface;
  if (!m_imp->m_surface->isValid()) m_imp->m_surface->create();
  QSurfaceFormat format;
  m_imp->m_context->setFormat(format);
  m_imp->m_context->create();

  makeCurrent();
  // Null when the context is older than OpenGL 3.0: shader fxs are disabled.
  m_imp->m_gl = m_imp->m_context->versionFunctions<QOpenGLFunctions_3_0>();
  if (m_imp->m_gl && !m_imp->m_gl->initializeOpenGLFunctions())
    m_imp->m_gl = 0;
  doneCurrent();
}

//--------------------------------------------------------

ShadingContext::~ShadingContext() {
  // Destructor of QGLPixelBuffer calls QOpenGLContext::makeCurrent()
  // internally,
  // so the current thread must be the owner of QGLPixelBuffer context,
  // when the destructor of m_imp->m_context is called.
  m_imp->m_context->moveToThread(QThread::currentThread());
}

//--------------------------------------------------------

ShadingContext::Support ShadingContext::support() {
  return !QOpenGLShaderProgram::hasOpenGLShaderPrograms() ? NO_SHADERS : OK;
}

//--------------------------------------------------------

bool ShadingContext::isValid() const {
  return m_imp->m_context->isValid() && m_imp->m_gl;
}

//--------------------------------------------------------

QOpenGLFunctions_3_0 *ShadingContext::gl() const { return m_imp->m_gl; }

//--------------------------------------------------------

void ShadingContext::makeCurrent() {
  m_imp->m_context->moveToThread(QThread::currentThread());
  // Not create new context, use existing one
  if (!m_imp->m_context->isValid()) {
    QSurfaceFormat format;
    m_imp->m_context->setFormat(format);
    m_imp->m_context->create();
  }
  m_imp->m_context->makeCurrent(m_imp->m_surface);
}

//--------------------------------------------------------

void ShadingContext::doneCurrent() {
  m_imp->m_context->doneCurrent();
  m_imp->m_context->moveToThread(0);
}

//--------------------------------------------------------

bool ShadingContext::resize(int lx, int ly,
                            const QOpenGLFramebufferObjectFormat &fmt) {
  if (m_imp->m_fbo.get() && m_imp->m_fbo->width() == lx &&
      m_imp->m_fbo->height() == ly && m_imp->m_fbo->format() == fmt)
    return true;

  if (lx == 0 || ly == 0) {
    m_imp->m_fbo.reset(0);
    return true;
  }

  m_imp->m_fbo.reset(new QOpenGLFramebufferObject(lx, ly, fmt));
  if (!m_imp->m_fbo->isValid()) {  // Too large, or out of GPU memory
    m_imp->m_fbo.reset(0);
    return false;
  }

  m_imp->m_fbo->bind();
  return true;
}

//--------------------------------------------------------

QOpenGLFramebufferObjectFormat ShadingContext::format() const {
  QOpenGLFramebufferObject *fbo = m_imp->m_fbo.get();
  return fbo ? m_imp->m_fbo->format() : QOpenGLFramebufferObjectFormat();
}

//--------------------------------------------------------

TDimension ShadingContext::size() const {
  QOpenGLFramebufferObject *fbo = m_imp->m_fbo.get();
  return fbo ? TDimension(fbo->width(), fbo->height()) : TDimension();
}

//--------------------------------------------------------

void ShadingContext::addShaderProgram(const QString &shaderName,
                                      QOpenGLShaderProgram *program) {
  std::map<QString, CompiledShader>::iterator st =
      m_imp->m_shaderPrograms
          .insert(std::make_pair(shaderName, CompiledShader()))
          .first;

  st->second.m_program.reset(program);
}

//--------------------------------------------------------

void ShadingContext::addShaderProgram(const QString &shaderName,
                                      QOpenGLShaderProgram *program,
                                      const QDateTime &lastModified) {
  std::map<QString, CompiledShader>::iterator st =
      m_imp->m_shaderPrograms
          .insert(std::make_pair(shaderName, CompiledShader()))
          .first;

  st->second.m_program.reset(program);
  st->second.m_lastModified = lastModified;
}

//--------------------------------------------------------


//--------------------------------------------------------

QOpenGLShaderProgram *ShadingContext::shaderProgram(
    const QString &shaderName) const {
  std::map<QString, CompiledShader>::iterator st =
      m_imp->m_shaderPrograms.find(shaderName);

  return (st != m_imp->m_shaderPrograms.end()) ? st->second.m_program.get() : 0;
}

//--------------------------------------------------------

QDateTime ShadingContext::lastModified(const QString &shaderName) const {
  std::map<QString, CompiledShader>::iterator st =
      m_imp->m_shaderPrograms.find(shaderName);

  return (st != m_imp->m_shaderPrograms.end()) ? st->second.m_lastModified
                                               : QDateTime();
}

//--------------------------------------------------------

std::pair<QOpenGLShaderProgram *, QDateTime> ShadingContext::shaderData(
    const QString &shaderName) const {
  std::map<QString, CompiledShader>::iterator st =
      m_imp->m_shaderPrograms.find(shaderName);

  return (st != m_imp->m_shaderPrograms.end())
             ? std::make_pair(st->second.m_program.get(),
                              st->second.m_lastModified)
             : std::make_pair((QOpenGLShaderProgram *)0, QDateTime());
}

//--------------------------------------------------------

GLuint ShadingContext::loadTexture(const TRasterP &src, GLuint texUnit) {
  GLint maxSize = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
  if (src->getLx() > maxSize || src->getLy() > maxSize) return 0;

  m_imp->m_gl->glActiveTexture(GL_TEXTURE0 + texUnit);

  GLuint texId;
  glGenTextures(1, &texId);
  glBindTexture(GL_TEXTURE_2D, texId);

  // Linear filtering: shaders sampling between texels (blurs) get a smooth
  // read for one fetch. Reads at texel centers are unchanged.
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);

  glPixelStorei(GL_UNPACK_ROW_LENGTH, src->getWrap());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  bool is32       = (bool)TRaster32P(src);
  GLenum chanType = is32 ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT;

  while (glGetError() != GL_NO_ERROR) {
  }

  glTexImage2D(GL_TEXTURE_2D,
               0,                           // one level only
               is32 ? GL_RGBA8 : GL_RGBA16,  // keep 16 bits per channel
               src->getLx(),                // width
               src->getLy(),                // height
               0,                           // border size
               TGL_FMT,                     // pixel format
               chanType,                    // channel data type
               (GLvoid *)src->getRawData());

  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

  if (glGetError() != GL_NO_ERROR) {
    glDeleteTextures(1, &texId);
    return 0;
  }

  return texId;
}

//----------------------------------------------------------------------

void ShadingContext::unloadTexture(GLuint texId) {
  glDeleteTextures(1, &texId);
}

//--------------------------------------------------------

void ShadingContext::draw(const TRasterP &dst) {
  assert("ShadingContext::resize() must be invoked at least once before this" &&
         m_imp->m_fbo.get());

  int lx = dst->getLx(),
      ly = dst->getLy();  // NOTE: We're not using m_imp->m_fbo's size, since
                          // it could be possibly greater than the required
                          // destination surface.

  m_imp->initMatrix(lx, ly);  // This call sets the OpenGL viewport to this
                              // size - and matches (1, 1) to dst's (lx, ly)

  // Pixels a shader leaves unwritten must be transparent, not the previous
  // tile's.
  glClearColor(0.0, 0.0, 0.0, 0.0);
  glClear(GL_COLOR_BUFFER_BIT);

  // Draw in bands, waiting for each one: Windows resets the display driver
  // when a single GPU job runs for more than 2 seconds (TDR), which a heavy
  // shader on a 4K tile can do in one draw call.
  const int bandHeight = 32;
  for (int y0 = 0; y0 < ly; y0 += bandHeight) {
    int y1 = std::min(y0 + bandHeight, ly);

    glBegin(GL_QUADS);

    glVertex2f(0.0, y0);
    glVertex2f(lx, y0);
    glVertex2f(lx, y1);
    glVertex2f(0.0, y1);

    glEnd();
    glFinish();
  }

  glPixelStorei(GL_PACK_ROW_LENGTH, dst->getWrap());

  // Read the fbo to dst
  if (TRaster32P ras32 = dst)
    glReadPixels(0, 0, lx, ly, GL_BGRA_EXT, GL_UNSIGNED_BYTE,
                 dst->getRawData());
  else {
    assert(TRaster64P(dst));
    glReadPixels(0, 0, lx, ly, GL_BGRA_EXT, GL_UNSIGNED_SHORT,
                 dst->getRawData());
  }

  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
}

//--------------------------------------------------------

void ShadingContext::transformFeedback(int varyingsCount,
                                       const GLsizeiptr *varyingSizes,
                                       GLvoid **bufs) {
  QOpenGLFunctions_3_0 *f = m_imp->m_gl;

  // Generate buffer objects
  std::vector<GLuint> bufferObjectNames(varyingsCount, 0);

  f->glGenBuffers(varyingsCount, &bufferObjectNames[0]);

  for (int v = 0; v != varyingsCount; ++v) {
    f->glBindBuffer(GL_ARRAY_BUFFER, bufferObjectNames[v]);
    f->glBufferData(GL_ARRAY_BUFFER, varyingSizes[v], bufs[v], GL_STATIC_READ);
    f->glBindBuffer(GL_ARRAY_BUFFER, 0);

    f->glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, v, bufferObjectNames[v]);
  }

  // Draw a single vertex, with rasterization disabled
  glEnable(GL_RASTERIZER_DISCARD);
  f->glBeginTransformFeedback(GL_POINTS);
  glBegin(GL_POINTS);
  glVertex2f(0.0f, 0.0f);
  glEnd();
  f->glEndTransformFeedback();
  glDisable(GL_RASTERIZER_DISCARD);

  // Retrieve transformed data
  for (int v = 0; v != varyingsCount; ++v) {
    f->glBindBuffer(GL_ARRAY_BUFFER, bufferObjectNames[v]);
    f->glGetBufferSubData(GL_ARRAY_BUFFER, 0, varyingSizes[v], bufs[v]);
  }

  f->glBindBuffer(GL_ARRAY_BUFFER, 0);

  // Delete buffer objects
  f->glDeleteBuffers(varyingsCount, &bufferObjectNames[0]);
}
