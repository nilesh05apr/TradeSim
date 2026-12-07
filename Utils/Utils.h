#include<iostream>
#include<string>
#include<mutex>
#include<atomic>
#include<memory>
#include "../Order/Order.h"

#ifndef UTILS_H
#define UTILS_H

namespace Utils {
    class Logger {
        public:
        static Logger& getInstance();
        // Logging is enabled by default; benchmarks/tests may silence it.
        static void setEnabled(bool enabled);
        // Cheap check callers should use before building a log message on a hot path.
        static bool isEnabled() { return enabled_.load(std::memory_order_relaxed); }
        void log(const std::string& message);
        void info(const std::string& message);
        void error(const std::string& message);
        void debug(const std::string& message);
        void success(const std::string& message);
        void warning(const std::string& message);

        private:
        Logger() {}
        Logger(const Logger&) = delete;
        Logger& operator=(const Logger&) = delete;
        static std::once_flag init_instance_flag;
        static std::unique_ptr<Utils::Logger> instance;
        std::mutex log_mutex;
        static std::atomic<bool> enabled_;
    };

std::string toString(Order::OrderType type);

}

#endif // UTILS_H