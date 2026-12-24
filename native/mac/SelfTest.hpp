#pragma once

#ifdef RM_DEV_TOOLS

#include "../src/Core.hpp"

namespace rm {

bool RunPlatformSelfTest(std::wstring& report);
// Installs a release into `applications` instead of /Applications. A package or
// a partial download in `cache` is used like after an interrupted download.
int RunInstallerTest(const std::string& version, const fs::path& cache,
                     const fs::path& applications);
// Helper process of the crash cleanup test.
int RunOrphanTestProcess(const fs::path& root);

}  // namespace rm

#endif  // RM_DEV_TOOLS
