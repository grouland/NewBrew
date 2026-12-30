#include <ui/MainApplication.hpp>
#include <ui/MainLayout.hpp>
#include <app/I18n.hpp>
#include <catalog/GameMetadata.hpp>
#include <net/HttpClient.hpp>

#include <cstring>

namespace pinx::ui {
namespace {

// First run: follow the console, falling back to English.
std::string SystemLanguage() {
    std::string lang = "en-US";
    if(R_FAILED(setInitialize())) return lang;
    u64 code = 0;
    if(R_SUCCEEDED(setGetSystemLanguage(&code))) {
        char text[9] = {};
        std::memcpy(text, &code, 8);
        if(std::strncmp(text, "pt", 2) == 0) lang = "pt-BR";
        if(std::strncmp(text, "es", 2) == 0) lang = "es";
    }
    setExit();
    return lang;
}

}

MainApplication::MainApplication(pu::ui::render::Renderer::Ref renderer)
    : pu::ui::Application(renderer) {}

void MainApplication::OnLoad() {
    config_ = pinx::app::Config::Load();
    pinx::net::SetSeveralConnections(config_.several_connections);
    if(config_.language.empty()) config_.language = SystemLanguage();
    if(!pinx::app::Config::Exists()) config_.Save();  // the data of PortNX is not looked for again
    pinx::i18n::Init(config_.language);
    pinx::catalog::SetMetadataLanguage(pinx::catalog::LanguageOf(config_.language));
    layout_ = MainLayout::New(this);
    this->LoadLayout(layout_);
}

}
