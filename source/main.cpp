#include <switch.h>
#include <app/Updater.hpp>
#include <install/es_ipc.h>
#include <install/NcmWrapper.hpp>
#include <install/ns_ext_ipc.h>
#include <ui/MainApplication.hpp>

int main(int argc, char *argv[]) {
    pinx::app::Updater::SetSelf(argc > 0 ? argv[0] : nullptr);
    if(pinx::app::Updater::ApplyPending()) return 0;
    socketInitializeDefault();
    splInitialize();
    splCryptoInitialize();
    ncmInitialize();
    esInitialize();
    nsInitialize();
    nsextInitialize();

    pinx::install::CanInstall();  // asked once, before the threads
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
