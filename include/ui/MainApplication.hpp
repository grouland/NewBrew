#pragma once

#include <pu/Plutonium>
#include <app/Config.hpp>
#include <download/DownloadManager.hpp>
#include <install/InstallManager.hpp>

namespace pinx::ui {

class MainLayout;

class MainApplication : public pu::ui::Application {
public:
    PU_SMART_CTOR(MainApplication)
    explicit MainApplication(pu::ui::render::Renderer::Ref renderer);

    void OnLoad() override;
    // Ends the loop after this frame. Close(), which destroys the window, is up to main():
    // Plutonium still draws with it after the code of a screen returns.
    void Leave() { is_shown = false; }

    pinx::app::Config               *GetConfig()     { return &config_;     }
    pinx::download::DownloadManager *GetDownloader() { return &downloader_; }
    pinx::install::InstallManager   *GetInstaller()  { return &installer_;  }

private:
    pinx::app::Config               config_;
    pinx::download::DownloadManager downloader_;
    pinx::install::InstallManager   installer_;
    std::shared_ptr<MainLayout>     layout_;
};

}
