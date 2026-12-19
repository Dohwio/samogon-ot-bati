// САМОГОН ОТ БАТИ · сеть: скачивание с прогрессом (Windows: WinHTTP, Linux: curl)
#pragma once
#include <functional>
#include <string>

namespace sg::net {

// прогресс: pct 0..100, stage — человекочитаемая стадия
using Progress = std::function<void(int pct, const std::string& stage)>;

bool fetchText(const std::string& url, std::string* out, std::string* err,
               int timeoutSec = 60);
bool download(const std::string& url, const std::string& dst, Progress* pb,
              std::string* err, int timeoutSec = 900);

} // namespace sg::net
