#pragma once

#include <string>

namespace I18n {

// Preference: "system", "it" o "en". "system" segue la lingua del sistema operativo.
void configure(const std::string& preference);
const std::string& language();
bool isEnglish();
std::string tr(const std::string& italianText);

} // namespace I18n
