#include "../../lib/ffgl/FFGLPluginSDK.h"
#include "../../lib/ffglex/FFGLShader.h"
#include "../../lib/ffglex/FFGLScreenQuad.h"
#include "../../lib/ffglex/FFGLScopedShaderBinding.h"
#include "../../lib/ffglex/FFGLScopedSamplerActivation.h"

#include <string>
#include <vector>
#include <filesystem>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace fs = std::filesystem;

enum ParamID : FFUInt32
{
    PARAM_NEXT = 0,
    PARAM_PREV = 1,
    PARAM_TAKE = 2,
    PARAM_RELOAD = 3
};

static const char vertexShaderCode[] = R"(#version 410 core
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;
out vec2 uv;
void main()
{
    gl_Position = vPosition;
    uv = vUV;
}
)";

static const char fragmentShaderCode[] = R"(#version 410 core
uniform sampler2D inputTexture;
in vec2 uv;
out vec4 fragColor;
void main()
{
    // Inverte o eixo Y porque o stb_image carrega de cima para baixo e o OpenGL de baixo para cima
    fragColor = texture( inputTexture, vec2( uv.x, 1.0 - uv.y ) );
}
)";

class FFGLSlideshow : public CFFGLPlugin
{
private:
    std::vector<GLuint> textureIDs;
    int previewIndex = 0;
    int liveIndex = 0;

    std::string folderPath = "C:/ResolumeSlideshow/";

    float paramNext = 0.0f;
    float paramPrev = 0.0f;
    float paramTake = 0.0f;
    float paramReload = 0.0f;

    ffglex::FFGLShader shader;
    ffglex::FFGLScreenQuad quad;

    void LoadImagesFromFolder()
    {
        for( GLuint tex : textureIDs )
        {
            glDeleteTextures( 1, &tex );
        }
        textureIDs.clear();
        previewIndex = 0;
        liveIndex = 0;

        if( !fs::exists( folderPath ) || !fs::is_directory( folderPath ) )
            return;

        for( const auto& entry : fs::directory_iterator( folderPath ) )
        {
            if( !entry.is_regular_file() )
                continue;

            std::string ext = entry.path().extension().string();
            if( ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".JPG" || ext == ".JPEG" || ext == ".PNG" )
            {
                int width = 0, height = 0, channels = 0;
                unsigned char* data = stbi_load( entry.path().string().c_str(), &width, &height, &channels, 4 );

                if( data )
                {
                    GLuint texID = 0;
                    glGenTextures( 1, &texID );
                    glBindTexture( GL_TEXTURE_2D, texID );

                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );

                    glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data );

                    textureIDs.push_back( texID );
                    stbi_image_free( data );
                }
            }
        }
        glBindTexture( GL_TEXTURE_2D, 0 );
    }

public:
    FFGLSlideshow()
    {
        SetMinInputs( 0 );
        SetMaxInputs( 0 );

        SetParamInfo( PARAM_NEXT, "Next Photo", FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_PREV, "Prev Photo", FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_TAKE, "TAKE (Live)", FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_RELOAD, "Reload Folder", FF_TYPE_EVENT, 0.0f );
    }

    ~FFGLSlideshow() override {}

    FFResult InitGL( const FFGLViewportStruct* vp ) override
    {
        if( !shader.Compile( vertexShaderCode, fragmentShaderCode ) )
        {
            DeInitGL();
            return FF_FAIL;
        }
        if( !quad.Initialise() )
        {
            DeInitGL();
            return FF_FAIL;
        }

        LoadImagesFromFolder();
        return CFFGLPlugin::InitGL( vp );
    }

    FFResult DeInitGL() override
    {
        for( GLuint tex : textureIDs )
        {
            glDeleteTextures( 1, &tex );
        }
        textureIDs.clear();

        shader.FreeGLResources();
        quad.Release();
        return CFFGLPlugin::DeInitGL();
    }

    FFResult ProcessOpenGL( ProcessOpenGLStruct* pGL ) override
    {
        // Botão Reload Folder
        if( paramReload > 0.5f )
        {
            LoadImagesFromFolder();
            paramReload = 0.0f;
        }

        if( textureIDs.empty() )
            return FF_SUCCESS;

        int numPhotos = static_cast<int>( textureIDs.size() );

        // Lógica dos botões de evento
        if( paramNext > 0.5f )
        {
            previewIndex = ( previewIndex + 1 ) % numPhotos;
            paramNext = 0.0f;
        }
        if( paramPrev > 0.5f )
        {
            previewIndex = ( previewIndex - 1 + numPhotos ) % numPhotos;
            paramPrev = 0.0f;
        }
        if( paramTake > 0.5f )
        {
            liveIndex = previewIndex;
            paramTake = 0.0f;
        }

        if( liveIndex >= numPhotos )
            liveIndex = 0;

        // Renderização moderna via OpenGL Core Profile (Shader + ScreenQuad)
        ffglex::ScopedShaderBinding shaderBinding( shader.GetGLID() );
        ffglex::ScopedSamplerActivation activateSampler( 0 );

        glBindTexture( GL_TEXTURE_2D, textureIDs[ liveIndex ] );
        shader.Set( "inputTexture", 0 );

        quad.Draw();

        glBindTexture( GL_TEXTURE_2D, 0 );
        return FF_SUCCESS;
    }

    FFResult SetFloatParameter( unsigned int dwIndex, float value ) override
    {
        switch( dwIndex )
        {
        case PARAM_NEXT:
            paramNext = value;
            return FF_SUCCESS;
        case PARAM_PREV:
            paramPrev = value;
            return FF_SUCCESS;
        case PARAM_TAKE:
            paramTake = value;
            return FF_SUCCESS;
        case PARAM_RELOAD:
            paramReload = value;
            return FF_SUCCESS;
        default:
            return FF_FAIL;
        }
    }

    float GetFloatParameter( unsigned int dwIndex ) override
    {
        switch( dwIndex )
        {
        case PARAM_NEXT:
            return paramNext;
        case PARAM_PREV:
            return paramPrev;
        case PARAM_TAKE:
            return paramTake;
        case PARAM_RELOAD:
            return paramReload;
        default:
            return 0.0f;
        }
    }
};

static CFFGLPluginInfo PluginInfo(
    PluginFactory<FFGLSlideshow>,
    "SLID",
    "Manual Slideshow",
    2,
    1,
    1,
    000,
    FF_SOURCE,
    "Manual Image Slideshow Generator",
    "Custom FFGL Plugin"
);
