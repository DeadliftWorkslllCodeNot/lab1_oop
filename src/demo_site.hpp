#pragma once
#include <functional>
#include <string>

// Держит локальный учебный сайт открытым на протяжении вызова demo.
void withDemoSite(const std::function<void(const std::string&)>& demo);
