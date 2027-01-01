#import <AppKit/AppKit.h>
#include "app_setup.h"
#include "library.h"
#include "program.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {
namespace fs = std::filesystem;

std::string timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm brokenDown{};
    localtime_r(&now, &brokenDown);
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &brokenDown);
    return text;
}

bool redirectToLog(std::string& error) {
    std::error_code ec;
    const fs::path directory = library::logDirectory();
    fs::create_directories(directory, ec);
    if (ec) {
        error = "無法建立執行紀錄資料夾：" + directory.string();
        return false;
    }
    const fs::path file = directory /
        ("SF2HD-" + timestamp() + "-" + std::to_string(getpid()) + ".log");
    const int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) {
        error = "無法開啟執行紀錄：" + file.string();
        return false;
    }
    if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        error = "無法將輸出導向執行紀錄";
        return false;
    }
    close(fd);
    std::fprintf(stdout, "SF2HD App started: %s\n", file.c_str());
    std::fflush(stdout);
    return true;
}

void pruneLogs() {
    struct Entry {
        fs::path path;
        fs::file_time_type modified;
    };
    std::vector<Entry> entries;
    std::error_code ec;
    const fs::path directory = library::logDirectory();
    fs::directory_iterator it(directory, ec), end;
    while (!ec && it != end) {
        const auto path = it->path();
        const auto name = path.filename().string();
        std::error_code typeError;
        if (it->is_regular_file(typeError) && !typeError &&
            name.rfind("SF2HD-", 0) == 0 && path.extension() == ".log") {
            std::error_code timeError;
            const auto modified = fs::last_write_time(path, timeError);
            if (!timeError) entries.push_back({path, modified});
        }
        it.increment(ec);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.modified != b.modified) return a.modified > b.modified;
        return a.path.filename() > b.path.filename();
    });
    for (std::size_t i = 5; i < entries.size(); ++i) {
        std::error_code removeError;
        fs::remove(entries[i].path, removeError);
    }
}

void showError(const std::string& message) {
    NSString* text = [NSString stringWithUTF8String:message.empty() ? "未知錯誤" : message.c_str()];
    if (!text) text = @"未知錯誤";
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"SF2HD 無法啟動";
    alert.informativeText = text;
    [alert addButtonWithTitle:@"確定"];
    [NSApp activateIgnoringOtherApps:YES];
    [alert runModal];
}
} // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        std::string logError;
        (void)redirectToLog(logError);
        std::string error;
        int result = 1;
        try {
            result = SF2HDProgramMain(argc, argv, SF2HDConfigureAppPaths, &error);
        } catch (const std::exception& exception) {
            error = exception.what();
        } catch (...) {
            error = "未知錯誤";
        }
        if (result != 0) showError(error.empty() ? logError : error);
        pruneLogs();
        return result;
    }
}
