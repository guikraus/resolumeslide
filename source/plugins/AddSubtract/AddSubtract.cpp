#define NOMINMAX
#include <windows.h>
#include <wincodec.h>

#include "../../lib/ffgl/FFGLPluginSDK.h"
#include "../../lib/ffglex/FFGLShader.h"
#include "../../lib/ffglex/FFGLScreenQuad.h"
#include "../../lib/ffglex/FFGLScopedShaderBinding.h"
#include "../../lib/ffglex/FFGLScopedSamplerActivation.h"

#include <string>
#include <vector>
#include <filesystem>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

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
    fragColor = texture( inputTexture, vec2( uv.x, 1.0 - uv.y ) );
}
)";

// Carrega JPG/PNG/BMP nativamente pelo Windows Imaging Component (WIC)
static bool LoadImageWIC( const std::wstring& filePath, std::vector<unsigned char>& outPixels, int& outWidth, int& outHeight )
{
    IWICImagingFactory* factory = nullptr;
    if( FAILED( CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) ) ) )
        return false;

    IWICBitmapDecoder* decoder = nullptr;
    if( FAILED( factory->CreateDecoderFromFilename( filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder ) ) )
    {
        factory->Release();
        return false;
    }

    IWICBitmapFrameDecode* frame = nullptr;
    if( FAILED( decoder->GetFrame( 0, &frame ) ) )
    {
        decoder->Release();
        factory->Release();
        return false;
    }

    UINT w = 0, h = 0;
    frame->GetSize( &w, &h );

    IWICFormatConverter* converter = nullptr;
    if( FAILED( factory->CreateFormatConverter( &converter ) ) )
    {
        frame->Release();
        decoder->Release();
        factory->Release();
        return false;
    }

    if( FAILED( converter->Initialize( frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) ) )
    {
        converter->Release();
        frame->Release();
        decoder->Release();
        factory->Release();
        return false;
    }

    outWidth = static_cast<int>( w );
    outHeight = static_cast<int>( h );
    outPixels.resize( w * h * 4 );

    HRESULT hr = converter->CopyPixels( nullptr, w * 4, static_cast<UINT>( outPixels.size() ), outPixels.data() );

    converter->Release();
    frame->Release();
    decoder->Release();
    factory->Release();

    return SUCCEEDED( hr );
}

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

        CoInitializeEx( nullptr, COINIT_MULTITHREADED );

        for( const auto& entry : fs::directory_iterator( folderPath ) )
        {
            if( !entry.is_regular_file() )
                continue;

            std::string ext = entry.path().extension().string();
            if( ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".JPG" || ext == ".JPEG" || ext == ".PNG" )
            {
                int width = 0, height = 0;
                std::vector<unsigned char> pixels;

                if( LoadImageWIC( entry.path().wstring(), pixels, width, height ) )
                {
                    GLuint texID = 0;
                    glGenTextures( 1, &texID );
                    glBindTexture( GL_TEXTURE_2D, texID );

                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
                    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );

                    glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data() );

                    textureIDs.push_back( texID );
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
        if( paramReload > 0.5f )
        {
            LoadImagesFromFolder();
            paramReload = 0.0f;
        }

        if( textureIDs.empty() )
            return FF_SUCCESS;

        int numPhotos = static_cast<int>( textureIDs.size() );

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
