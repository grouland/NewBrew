#include <switch.h>
#include <app/Updater.hpp>
#include <install/es_ipc.h>
#include <install/NcmWrapper.hpp>
#include <install/ns_ext_ipc.h>
#include <net/HttpClient.hpp>
#include <ui/MainApplication.hpp>

// The usual buffers hold a fast network back: with little room for what arrives, the other
// side stops and waits. An applet has little memory, and keeps the usual ones.
static void StartSockets() {
    const auto type = appletGetAppletType();
    if(type == AppletType_Application || type == AppletType_SystemApplication) {
        SocketInitConfig big = *socketGetDefaultInitConfig();
        big.tcp_rx_buf_size     = 128 * 1024;
        big.tcp_rx_buf_max_size = 4 * 1024 * 1024;
        big.sb_efficiency       = 8;
        big.num_bsd_sessions    = 6;  // stores, covers, a download and an installation at once
        if(R_SUCCEEDED(socketInitialize(&big))) return;
        big.num_bsd_sessions = 3;
        if(R_SUCCEEDED(socketInitialize(&big))) return;
    }
    socketInitializeDefault();
}

int main(int argc, char *argv[]) {
    pinx::app::Updater::SetSelf(argc > 0 ? argv[0] : nullptr);
    if(pinx::app::Updater::ApplyPending()) return 0;
    StartSockets();
    splInitialize();
    splCryptoInitialize();
    ncmInitialize();
    esInitialize();
    nsInitialize();
    nsextInitialize();

    // Asked once, before the threads. What cannot install is an emulator.
    pinx::net::SetLargeReads(pinx::install::CanInstall());
    pinx::install::CleanupStalePlaceholders();

    auto renderer_opts = pu::ui::render::RendererInitOptions(SDL_INIT_EVERYTHING,
                             pu::ui::render::RendererHardwareFlags);
    renderer_opts.UseRomfs();
    renderer_opts.SetPlServiceType(PlServiceType_User);
    renderer_opts.AddDefaultAllSharedFonts();
    renderer_opts.SetInputPlayerCount(1);
    renderer_opts.AddInputNpadStyleTag(HidNpadStyleSet_NpadStandard);
    renderer_opts.AddInputNpadIdType(HidNpadIdType_Handheld);
    renderer_opts.AddInputNpadIdType(HidNpadIdType_No1);

    renderer_opts.AddExtraDefaultFontSize(72);
    renderer_opts.AddExtraDefaultFontSize(56);

    auto renderer = pu::ui::render::Renderer::New(renderer_opts);
    auto app = pinx::ui::MainApplication::New(renderer);
    app->Load();
    app->ShowWithFadeIn();
    app->Close();

    app->GetInstaller()->shutdown();
    app->GetDownloader()->shutdown();

    nsextExit();
    nsExit();
    esExit();
    ncmExit();
    splCryptoExit();
    splExit();
    socketExit();

    // Here because the window, now closed, reads its images from the file of the app.
    pinx::app::Updater::Finish();
    return 0;
}
