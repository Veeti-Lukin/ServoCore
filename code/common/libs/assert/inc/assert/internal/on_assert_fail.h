#pragma once

namespace assert::internal {

void onAssertFail(const char* expression, const char* message, const char* file, int line);
void onAssertFail();

}  // namespace assert::internal
