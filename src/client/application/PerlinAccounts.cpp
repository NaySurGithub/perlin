#include "client/application/LaunchOverrides.hpp"
#include "util/Log.hpp"
#include "client/application/Perlin.hpp"
#include "client/application/PerlinInternal.hpp"
#include "client/services/account/XboxLogin.hpp"
#include "client/services/account/JavaLogin.hpp"
#include "network/JavaTarget.hpp"

namespace perlin {
    void Perlin::LoadAccounts() {
        if (ApplyLaunchOverrides(options, args).signOut) {
            xbox::Account::SignOut(paths::DataDir() + "/auth.json");
            Log("auth", "saved Microsoft login removed");
        }
        services::AccountService::Config config;
        config.dataDir = paths::DataDir();
        config.onlineLogin = options.onlineLogin;
        config.playerName = options.playerName;
        config.openLogin = [](const std::string& path) -> std::shared_ptr<services::AccountService::Login> {
            if (services::JavaLogin::IsPath(path)) return std::make_shared<services::JavaLogin>(path);
            return std::make_shared<services::XboxLogin>(path);
        };
        config.forgetLogin = [](const std::string& path) { xbox::Account::SignOut(path); };
        config.submit = [this](std::function<void()> job) {
#ifdef __ANDROID__
            // Device-code polling may last several minutes; do not occupy a
            // shared worker needed by frame preparation or resource loading.
            return tasks.Run(std::move(job));
#else
            if (!workers)
                return false;
            workers->Submit(std::move(job));
            return true;
#endif
        };
        services::AccountService::Hooks hooks;
        hooks.showSignInCode = [this](const std::string& url, const std::string& code) {
            platform->ShowSignInCode(url, code);
        };
        hooks.log = [](const std::string& message) { Log("auth", "{}", message); };
        hooks.signInEnded = [this] { platform->CloseSignIn(); };
        appServices.accounts = std::make_unique<services::AccountService>(std::move(config), std::move(hooks));
        if (args.playerName.empty() && !args.login && !args.logout)
            ApplyActiveAccount();
        onlineThisRun = options.onlineLogin && !args.offline;
    }

    void Perlin::ApplyActiveAccount() {
        const services::AccountEntry* a = Accounts().Active();
        if (!a) return;
        options.onlineLogin = a->microsoft && !a->IsJava();
        if (!a->microsoft || a->IsJava())
            options.playerName = a->name;
        onlineThisRun = options.onlineLogin && !args.offline;
        if (a->skinKnown && (a->skin != options.skin || a->cape != options.cape)) {
            options.skin = a->skin;
            options.cape = a->cape;
            SkinConfig cfg = MakeSkinConfig(options.skin, options.cape, options.skinSlim);
            LoadedSkin loaded;
            std::string err;
            if (LoadSkinConfig(cfg, loaded, err))
                options.slimArms = loaded.slimArms;
            else
                Log("accounts", "skin: {}", err);
            pause.wardrobe.init = false;
        } else if (!a->skinKnown) {
            Accounts().SetSkin(a->id, options.skin, options.cape);
        }
        options.Save();
        PrewarmSignIn();
    }

    void Perlin::PrewarmSignIn() {
        if (!onlineThisRun || PERLIN_ENV("PERLIN_PREVIEW"))
            return;
        const auto* active = Accounts().Active();
        if (active && active->IsJava() && !Accounts().HasBedrockAccount()) return;
        const std::string path = Accounts().HasBedrockAccount() ? Accounts().BedrockAuthPath() : Accounts().ActiveAuthPath();
        const std::shared_ptr<services::AccountService::Login> login = Accounts().OpenLogin(path);
        if (login->HasSavedLogin())
            GameSession::PrewarmLogin(login->Native(), path);
    }
}
