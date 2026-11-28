#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <wincodec.h>

#include "../../lib/ffgl/FFGLPluginSDK.h"
#include "../../lib/ffglex/FFGLShader.h"
#include "../../lib/ffglex/FFGLScreenQuad.h"
#include "../../lib/ffglex/FFGLScopedShaderBinding.h"
#include "../../lib/ffglex/FFGLScopedSamplerActivation.h"

#include <string>
#include <vector>
#include <filesystem>
#include <algorithm>
#include <thread>
#include <atomic>
#include <mutex>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace fs = std::filesystem;

// Memória compartilhada entre a instância Preview e a instância Live
static std::mutex g_sharedMutex;
static std::string g_sharedFolder = "C:/ResolumeSlideshow";
static std::atomic<int> g_sharedLiveIndex{ 0 };
static std::atomic<int> g_sharedFolderVersion{ 1 };

enum ParamID : FFUInt32 {
    PARAM_BROWSE = 0,
    PARAM_NEXT   = 1,
    PARAM_PREV   = 2,
    PARAM_TAKE   = 3,
    PARAM_FIRST  = 4,
    PARAM_RELOAD = 5,
    PARAM_FOLDER = 6
};

static const char vertexShaderCode[] = R"(#version 410 core
layout( location = 0 ) in vec4 vPosition;
layout( location = 1 ) in vec2 vUV;
out vec2 uv;
void main() { gl_Position = vPosition; uv = vUV; }
)";

static const char fragmentShaderCode[] = R"(#version 410 core
uniform sampler2D inputTexture;
in vec2 uv;
out vec4 fragColor;
void main() { fragColor = texture( inputTexture, vec2( uv.x, 1.0 - uv.y ) ); }
)";

static std::string SelectFolderDialogThreadSafe() {
    std::string result;
    HRESULT hrInit = CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE );
    IFileOpenDialog* pfd = nullptr;
    if( SUCCEEDED( CoCreateInstance( CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &pfd ) ) ) ) {
        DWORD dwOptions = 0;
        if( SUCCEEDED( pfd->GetOptions( &dwOptions ) ) ) pfd->SetOptions( dwOptions | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM );
        pfd->SetTitle( L"Selecione a pasta com as fotos do Slideshow" );
        if( SUCCEEDED( pfd->Show( nullptr ) ) ) {
            IShellItem* psi = nullptr;
            if( SUCCEEDED( pfd->GetResult( &psi ) ) ) {
                PWSTR pszPath = nullptr;
                if( SUCCEEDED( psi->GetDisplayName( SIGDN_FILESYSPATH, &pszPath ) ) ) {
                    int sizeNeeded = WideCharToMultiByte( CP_UTF8, 0, pszPath, -1, nullptr, 0, nullptr, nullptr );
                    if( sizeNeeded > 0 ) {
                        result.resize( sizeNeeded - 1 );
                        WideCharToMultiByte( CP_UTF8, 0, pszPath, -1, result.data(), sizeNeeded, nullptr, nullptr );
                    }
                    CoTaskMemFree( pszPath );
                }
                psi->Release();
            }
        }
        pfd->Release();
    }
    if( SUCCEEDED( hrInit ) ) CoUninitialize();
    return result;
}

static bool LoadImageWIC( const std::wstring& filePath, std::vector<unsigned char>& outPixels, int& outWidth, int& outHeight ) {
    IWICImagingFactory* factory = nullptr;
    if( FAILED( CoCreateInstance( CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &factory ) ) ) ) return false;
    IWICBitmapDecoder* decoder = nullptr;
    if( FAILED( factory->CreateDecoderFromFilename( filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder ) ) ) { factory->Release(); return false; }
    IWICBitmapFrameDecode* frame = nullptr;
    if( FAILED( decoder->GetFrame( 0, &frame ) ) ) { decoder->Release(); factory->Release(); return false; }
    UINT w = 0, h = 0;
    frame->GetSize( &w, &h );
    IWICFormatConverter* converter = nullptr;
    if( FAILED( factory->CreateFormatConverter( &converter ) ) ) { frame->Release(); decoder->Release(); factory->Release(); return false; }
    if( FAILED( converter->Initialize( frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom ) ) ) { converter->Release(); frame->Release(); decoder->Release(); factory->Release(); return false; }
    outWidth = static_cast<int>( w );
    outHeight = static_cast<int>( h );
    outPixels.resize( w * h * 4 );
    HRESULT hr = converter->CopyPixels( nullptr, w * 4, static_cast<UINT>( outPixels.size() ), outPixels.data() );
    converter->Release(); frame->Release(); decoder->Release(); factory->Release();
    return SUCCEEDED( hr );
}
class FFGLSlideshow : public CFFGLPlugin {
private:
    std::vector<GLuint> textureIDs;
    int localIndex = 0;
    int lastFolderVersion = 0;
    int lastSharedLive = 0;
    std::atomic<bool> dialogOpen{ false };

    float rawBrowse = 0.0f, rawNext = 0.0f, rawPrev = 0.0f, rawTake = 0.0f, rawFirst = 0.0f, rawReload = 0.0f;
    std::atomic<int> pendingNext{ 0 };
    std::atomic<int> pendingPrev{ 0 };
    std::atomic<bool> pendingTake{ false };
    std::atomic<bool> pendingFirst{ false };
    std::atomic<bool> pendingBrowse{ false };

    ffglex::FFGLShader shader;
    ffglex::FFGLScreenQuad quad;

    void LoadImagesFromFolder() {
        for( GLuint tex : textureIDs ) glDeleteTextures( 1, &tex );
        textureIDs.clear();
        localIndex = 0;

        std::string cleanPath;
        {
            std::lock_guard<std::mutex> lock( g_sharedMutex );
            cleanPath = g_sharedFolder;
        }
        cleanPath.erase( std::remove( cleanPath.begin(), cleanPath.end(), '\"' ), cleanPath.end() );
        if( cleanPath.empty() ) return;

        std::error_code ec;
        fs::path p( cleanPath );
        if( !fs::exists( p, ec ) || !fs::is_directory( p, ec ) ) return;

        CoInitializeEx( nullptr, COINIT_MULTITHREADED );
        std::vector<fs::path> files;
        for( const auto& entry : fs::directory_iterator( p, ec ) ) {
            if( entry.is_regular_file( ec ) ) files.push_back( entry.path() );
        }
        std::sort( files.begin(), files.end() );

        for( const auto& filePath : files ) {
            std::string ext = filePath.extension().string();
            std::transform( ext.begin(), ext.end(), ext.begin(), ::tolower );
            if( ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp" ) {
                int width = 0, height = 0;
                std::vector<unsigned char> pixels;
                if( LoadImageWIC( filePath.wstring(), pixels, width, height ) ) {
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
    FFGLSlideshow() {
        SetMinInputs( 0 );
        SetMaxInputs( 0 );
        SetParamInfo( PARAM_BROWSE, "Select Folder", FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_NEXT,   "Next Photo",    FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_PREV,   "Prev Photo",    FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_TAKE,   "TAKE to Live",  FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_FIRST,  "First Photo",   FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_RELOAD, "Reload Folder", FF_TYPE_EVENT, 0.0f );
        SetParamInfo( PARAM_FOLDER, "Folder Path",   FF_TYPE_TEXT,  "C:/ResolumeSlideshow" );
    }

    ~FFGLSlideshow() override {}

    FFResult InitGL( const FFGLViewportStruct* vp ) override {
        if( !shader.Compile( vertexShaderCode, fragmentShaderCode ) || !quad.Initialise() ) { DeInitGL(); return FF_FAIL; }
        lastFolderVersion = 0;
        return CFFGLPlugin::InitGL( vp );
    }

    FFResult DeInitGL() override {
        for( GLuint tex : textureIDs ) glDeleteTextures( 1, &tex );
        textureIDs.clear();
        shader.FreeGLResources();
        quad.Release();
        return CFFGLPlugin::DeInitGL();
    }

    FFResult ProcessOpenGL( ProcessOpenGLStruct* pGL ) override {
        if( pendingBrowse.exchange( false ) ) {
            if( !dialogOpen.exchange( true ) ) {
                std::thread( [this]() {
                    std::string chosen = SelectFolderDialogThreadSafe();
                    if( !chosen.empty() ) {
                        std::lock_guard<std::mutex> lock( g_sharedMutex );
                        g_sharedFolder = chosen;
                        g_sharedLiveIndex = 0;
                        g_sharedFolderVersion++;
                    }
                    dialogOpen = false;
                } ).detach();
            }
        }

        int currentVersion = g_sharedFolderVersion.load();
        if( lastFolderVersion != currentVersion ) {
            LoadImagesFromFolder();
            lastFolderVersion = currentVersion;
        }
        if( textureIDs.empty() ) return FF_SUCCESS;

        int numPhotos = static_cast<int>( textureIDs.size() );

        // Se outra instância apertou "TAKE to Live", sincroniza automaticamente
        int sharedLive = g_sharedLiveIndex.load();
        if( sharedLive != lastSharedLive ) {
            lastSharedLive = sharedLive;
            localIndex = sharedLive % numPhotos;
        }

        if( pendingFirst.exchange( false ) ) localIndex = 0;
        int nSteps = pendingNext.exchange( 0 );
        int pSteps = pendingPrev.exchange( 0 );
        if( nSteps > 0 ) localIndex = ( localIndex + nSteps ) % numPhotos;
        if( pSteps > 0 ) localIndex = ( localIndex - ( pSteps % numPhotos ) + numPhotos ) % numPhotos;
        if( localIndex >= numPhotos || localIndex < 0 ) localIndex = 0;

        // Envia a foto atual desta instância para todas as outras instâncias (ex: do Preview para o Live)
        if( pendingTake.exchange( false ) ) {
            lastSharedLive = localIndex;
            g_sharedLiveIndex.store( localIndex );
        }

        ffglex::ScopedShaderBinding shaderBinding( shader.GetGLID() );
        ffglex::ScopedSamplerActivation activateSampler( 0 );
        glBindTexture( GL_TEXTURE_2D, textureIDs[ localIndex ] );
        shader.Set( "inputTexture", 0 );
        quad.Draw();
        glBindTexture( GL_TEXTURE_2D, 0 );
        return FF_SUCCESS;
    }

    FFResult SetTextParameter( unsigned int dwIndex, const char* value ) override {
        if( dwIndex == PARAM_FOLDER && value != nullptr ) {
            std::lock_guard<std::mutex> lock( g_sharedMutex );
            g_sharedFolder = value;
            g_sharedFolderVersion++;
            return FF_SUCCESS;
        }
        return FF_FAIL;
    }

    char* GetTextParameter( unsigned int dwIndex ) override {
        if( dwIndex == PARAM_FOLDER ) {
            std::lock_guard<std::mutex> lock( g_sharedMutex );
            return const_cast<char*>( g_sharedFolder.c_str() );
        }
        return nullptr;
    }

    FFResult SetFloatParameter( unsigned int dwIndex, float value ) override {
        switch( dwIndex ) {
            case PARAM_BROWSE:
                if( value > 0.5f && rawBrowse <= 0.5f ) pendingBrowse = true;
                rawBrowse = value;
                return FF_SUCCESS;
            case PARAM_NEXT:
                if( value > 0.5f && rawNext <= 0.5f ) pendingNext++;
                rawNext = value;
                return FF_SUCCESS;
            case PARAM_PREV:
                if( value > 0.5f && rawPrev <= 0.5f ) pendingPrev++;
                rawPrev = value;
                return FF_SUCCESS;
            case PARAM_TAKE:
                if( value > 0.5f && rawTake <= 0.5f ) pendingTake = true;
                rawTake = value;
                return FF_SUCCESS;
            case PARAM_FIRST:
                if( value > 0.5f && rawFirst <= 0.5f ) pendingFirst = true;
                rawFirst = value;
                return FF_SUCCESS;
            case PARAM_RELOAD:
                if( value > 0.5f && rawReload <= 0.5f ) g_sharedFolderVersion++;
                rawReload = value;
                return FF_SUCCESS;
            default:
                return FF_SUCCESS;
        }
    }

    float GetFloatParameter( unsigned int dwIndex ) override {
        switch( dwIndex ) {
            case PARAM_BROWSE: return rawBrowse;
            case PARAM_NEXT:   return rawNext;
            case PARAM_PREV:   return rawPrev;
            case PARAM_TAKE:   return rawTake;
            case PARAM_FIRST:  return rawFirst;
            case PARAM_RELOAD: return rawReload;
            default: return 0.0f;
        }
    }
};

static CFFGLPluginInfo PluginInfo(
    PluginFactory<FFGLSlideshow>,
    "SLID",
    "Manual Slideshow",
    2, 1, 1, 000,
    FF_SOURCE,
    "Manual Image Slideshow Generator",
    "Custom FFGL Plugin"
);
