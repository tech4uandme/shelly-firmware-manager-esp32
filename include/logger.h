#pragma once

namespace sfm {

class Logger {
 public:
  static void info(const char* message);
  static void warning(const char* message);
  static void error(const char* message);
  static void diagnostics();
};

}  // namespace sfm
