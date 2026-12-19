// САМОГОН ОТ БАТИ · рантаймы: реальные установщики (NGX/NuGet/GitHub) -> exeDir/runtimes
#pragma once
#include <string>
#include <vector>

#include "net.hpp"

namespace sg::rt {

struct Info {
    std::string id;
    std::string name;    // как в UI
    std::string version; // короткая строка версии
};

std::vector<Info> list();
bool installed(const std::string& id, std::vector<std::string>* files, int64_t* size);
// ставит в runtimesRoot()/<id>/; pb — прогресс, err — причина отказа
bool install(const std::string& id, net::Progress* pb, std::string* err,
             std::vector<std::string>* files);
// копирует установленные dll в папку игры (dlss/mfg и пр.)
int copyToGameDir(const std::string& gameDir, std::string* logmsg);

} // namespace sg::rt
