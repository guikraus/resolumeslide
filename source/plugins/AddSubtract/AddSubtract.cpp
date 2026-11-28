#include <FFGLPluginSDK.h>
#include <FFGLLogging.h>
#include <string>
#include <vector>
#include <filesystem>

// Biblioteca leve para carregar qualquer JPG ou PNG na GPU
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace fs = std::filesystem;

class FFGLSlideshow : public ffgl::Plugin {
private:
    std::vector<GLuint> textureIDs; // IDs das texturas na memória de vídeo (VRAM)
    int previewIndex = 0;           // Índice da foto que você está visualizando
    int liveIndex = 0;              // Índice da foto que está no telão (Ao Vivo)
    
    // Caminho da pasta no Windows onde você jogará as fotos
    std::string folderPath = "C:/ResolumeSlideshow/"; 

    // Variáveis para detectar o clique dos botões (Events)
    float paramNext = 0.0f;
    float paramPrev = 0.0f;
    float paramTake = 0.0f;

    void LoadImagesFromFolder() {
        // Limpa texturas antigas da GPU se a pasta for atualizada
        for (auto tex : textureIDs) glDeleteTextures(1, &tex);
        textureIDs.clear();

        if (!fs::exists(folderPath)) return;

        // Varre a pasta procurando arquivos de imagem soltos
        for (const auto& entry : fs::directory_iterator(folderPath)) {
            std::string ext = entry.path().extension().string();
            if (ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".JPG" || ext == ".PNG") {
                
                int width, height, channels;
                unsigned char* data = stbi_load(entry.path().string().c_str(), &width, &height, &channels, 4); // Força RGBA
                
                if (data) {
                    GLuint texID;
                    glGenTextures(1, &texID);
                    glBindTexture(GL_TEXTURE_2D, texID);
                    
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    
                    // Envia os pixels puros da foto direto para a VRAM da placa de vídeo
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
                    
                    textureIDs.push_back(texID);
                    stbi_image_free(data);
                }
            }
        }
    }

public:
    FFGLSlideshow() {
        // Define que o plugin é um GERADOR (Source nativa do Resolume)
        SetMinInputs(0);
        SetMaxInputs(0);
        
        // Cria os 3 botões na interface do Resolume Arena
        SetParamInfo(0, "Next Photo", FF_TYPE_EVENT, 0.0f);
        SetParamInfo(1, "Prev Photo", FF_TYPE_EVENT, 0.0f);
        SetParamInfo(2, "TAKE (Live)", FF_TYPE_EVENT, 0.0f);
    }

    FFResult InitGL() override {
        // Carrega todas as fotos da pasta assim que o Resolume inicia
        LoadImagesFromFolder();
        return FF_SUCCESS;
    }

    FFResult ProcessOpenGL() override {
        if (textureIDs.empty()) return FF_SUCCESS;

        int numPhotos = static_cast<int>(textureIDs.size());

        // Lógica dos botões na interface do Arena
        if (GetParamValue(0) > 0.5f && paramNext <= 0.5f) { // Detecta clique no Next
            previewIndex = (previewIndex + 1) % numPhotos;
        }
        if (GetParamValue(1) > 0.5f && paramPrev <= 0.5f) { // Detecta clique no Prev
            previewIndex = (previewIndex - 1 + numPhotos) % numPhotos;
        }
        if (GetParamValue(2) > 0.5f && paramTake <= 0.5f) { // Detecta clique no TAKE
            liveIndex = previewIndex; // Envia a foto do Preview para o Ao Vivo
        }

        // Atualiza o estado dos botões para o próximo frame
        paramNext = GetParamValue(0);
        paramPrev = GetParamValue(1);
        paramTake = GetParamValue(2);

        // Renderiza no Output do Resolume apenas a foto que recebeu o "TAKE"
        glBindTexture(GL_TEXTURE_2D, textureIDs[liveIndex]);
        
        // Desenha a imagem esticando perfeitamente na proporção da tela
        glBegin(GL_QUADS);
            glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f, -1.0f);
            glTexCoord2f(1.0f, 0.0f); glVertex2f(1.0f, -1.0f);
            glTexCoord2f(1.0f, 1.0f); glVertex2f(1.0f, 1.0f);
            glTexCoord2f(0.0f, 1.0f); glVertex2f(-1.0f, 1.0f);
        glEnd();

        glBindTexture(GL_TEXTURE_2D, 0);
        return FF_SUCCESS;
    }
};

// Registra o plugin de forma estática com os padrões exigidos pelo Resolume
static ffgl::PluginInstance p = ffgl::PluginInstance::Create< FFGLSlideshow >(
    "SLID",              // ID única de 4 letras
    "Manual Slideshow",   // Nome que aparece na lista do Resolume
    "Slideshow Generator",// Descrição curta
    1,                   // Versão maior
    0,                   // Versão menor
    FF_GENERATOR         // Tipo de plugin (Gerador)
);
