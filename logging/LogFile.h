#pragma once
#include "noncopyable.h"
#include <string>
class LogFile:noncopyable
{
public:
    struct LogFileOptions
    {
        size_t rollSize = 100*1024 * 1024;
        size_t maxFiles = 5;
        std::string directory="./logs";
        std::string basename="WerServer_";
    };
    enum class WriteResult
    {
        Ok,             // 正常写入
        Rolled,         // 本次触发了滚动并写入成功
        Failed,         // 写失败 / 打开失败
        DiskFull,       // 磁盘满（可选，需要判断 error_code）
        CircuitBroken   // 处于失败熔断中
    };
    LogFile();//委托构造
    explicit LogFile(const LogFileOptions&options);

    ~LogFile();
    
    WriteResult append(const char* logline,
         size_t len, 
         size_t& offset);
    bool flush();

    size_t currentIndex() const { return currentFileIndex_; }
    size_t writtenBytes() const { return writtenBytes_; }
    std::string currentFilename()const;
    void setFailCount(int count) {
        failCount_ = count;
    }
    
private:
    void        initialize();
    void        createDirectory();

    bool        openFile();
    bool        rollFile();
    bool        closeFile();

    bool        loadState();
    bool        saveState();
    std::string getLogFilename(size_t index) const;

    // 将指定数据完整写入 fd，处理 EINTR 和部分写入
    static bool writeAll(int fd, const char* data, size_t len);

    // 同步文件数据
    static bool syncFile(int fd);
private:
    LogFileOptions options_;
    
    int fd_ = -1;
    int failCount_ = 0;
    size_t writtenBytes_=0;
    size_t currentFileIndex_ = 0;
};