#pragma once
#include <functional>
#include "network/JavaExperiment.hpp"
#include <string>
#include <vector>

namespace perlin::services {
    struct AccountEntry {
        std::string id;
        bool microsoft = false;
        std::string name;
        std::string authFile;
        bool skinKnown = false;
        std::string skin, cape;
        bool IsJava() const { return microsoft && authFile.starts_with("accounts/java-auth-"); }
    };

    class AccountStore {
    public:
        using Forget = std::function<void(const std::string& authPath)>;
        void Load(const std::string& dataDir, bool onlineLogin, const std::string& playerName, Forget forget = {});
        void Save() const;

        std::vector<AccountEntry> Entries() const;
        bool HasHiddenJavaAccount() const;
        const AccountEntry* Active() const;
        std::string ActiveId() const { const auto* e = Active(); return e ? e->id : std::string(); }
        bool SetActive(const std::string& id);

        const AccountEntry& AddOffline(const std::string& name);
        const AccountEntry& AddMicrosoft(const std::string& gamertag, const std::string& authFile);
        void Rename(const std::string& id, const std::string& name);
        void SetSkin(const std::string& id, const std::string& skin, const std::string& cape);
        void Remove(const std::string& id);

        std::string NewAuthFile(bool java = false) const;
        std::string AuthPath(const AccountEntry& entry) const { return dataDir + "/" + entry.authFile; }

    private:
        std::string NewId(const char* prefix) const;
        void ForgetAuth(const std::string& authFile) const;
        std::string dataDir;
        Forget forgetAuth;
        std::vector<AccountEntry> entries;
        std::string activeId;
    };
}
