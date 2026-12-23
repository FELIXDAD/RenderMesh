#pragma once

#ifdef RM_DEV_TOOLS

#include "../src/Core.hpp"

namespace rm {

bool RunPlatformSelfTest(std::wstring& report);
// Helper process of the crash cleanup test.
int RunOrphanTestProcess(const fs::path& root);

}  // namespace rm

#endif  // RM_DEV_TOOLS
