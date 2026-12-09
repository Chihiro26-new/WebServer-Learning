#include "LogFile.h"
#include <fcntl.h>
#include <filesystem>
#include <unistd.h>
#include <fstream>
#include <sys/stat.h>
#include <iostream>
LogFile::LogFile()
    :LogFile(LogFileOptions{})
{

}
LogFile::LogFile(const LogFileOptions&options)
    :options_(options)
{
    if (options_.maxFiles == 0)
        throw std::invalid_argument(
            "maxFiles must be greater than 0"
        );
    if (options_.rollSize == 0)
        throw std::invalid_argument(
            "rollSize must be greater than 0"
        );

    initialize();
}

bool LogFile::writeAll(int fd, const char* data, size_t len)
{
    size_t offset = 0;

    while (offset < len)
    {
        ssize_t n = write(fd, data + offset, len - offset);

        if (n > 0)
        {
            offset += static_cast<size_t>(n);
        }
        else if (n < 0)
        {
            if (errno == EINTR)
                continue;

            return false;
        }
        else
        {
            // len > offset，但 write 返回 0
            return false;
        }
    }

    return true;
}

bool LogFile::syncFile(int fd)
{
    while (true)
    {
        if (fsync(fd) == 0)
            return true;

        if (errno == EINTR)
            continue;
        return false;
    }
}



void LogFile::initialize()
{
    createDirectory();
    // 加载上次的写入索引，失败则从最后一个开始，后面 +1 会落到 0
    if(!loadState())
        currentFileIndex_=options_.maxFiles-1;
    // 启动时总是切换到下一个文件，避免覆盖正在写的文件
    currentFileIndex_=
        (currentFileIndex_+1)%options_.maxFiles;
    // std::cerr << "initialize new index: "
    //           << currentFileIndex_ << '\n';
    if (!openFile())
    {
        throw std::runtime_error("Open log file failed: " 
            + getLogFilename(currentFileIndex_));
    }

    // 状态保存失败不视为初始化失败（文件已经成功打开）
    // 后续滚动时会再次尝试保存
    saveState();
}
std::string LogFile::getLogFilename(size_t index)const
{
    return options_.directory+"/"
    +options_.basename+std::to_string(index)
    +".log";
}
void LogFile::createDirectory()
{
    std::error_code ec;
    std::filesystem::create_directories(options_.directory,ec);

    if(ec)
    {
       throw std::runtime_error(
        "Create directory failed: " + ec.message()
        );
    }
}
std::string LogFile::currentFilename()const
{
    return getLogFilename(currentFileIndex_);
}
bool LogFile::openFile()
{
    std::string filename=getLogFilename(currentFileIndex_);
    fd_=open(filename.c_str(),
        O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC,
        0644);
    if(fd_<0)   return false;
    struct stat st{};

    if (fstat(fd_, &st) < 0)
    {
        closeFile();
        return false;
    }

    if (!S_ISREG(st.st_mode) || st.st_size < 0)
    {
        closeFile();
        return false;
    }
    writtenBytes_ = static_cast<size_t>(st.st_size);

    return true;
}
bool LogFile::closeFile()
{
    if(fd_<0)
        return true;
    int oldFd_=fd_;
    fd_=-1;
    return close(oldFd_)==0;
}
LogFile::~LogFile()
{
    if (fd_ >= 0)
    {
        syncFile(fd_);
        closeFile();
    }
}
LogFile::WriteResult LogFile::append(
    const char* logline,
    size_t len,
    size_t& offset)
{

    if (failCount_ > 0)
    {
        --failCount_;
        return WriteResult::CircuitBroken;
    }


    if (fd_ < 0 && !openFile())
        return WriteResult::Failed;

    if (offset > len)
        return WriteResult::Failed;

    bool rolled = false;

    // 只有尚未开始写入时，才允许滚动文件
    if (offset == 0 && writtenBytes_ > 0 &&
        (writtenBytes_ >= options_.rollSize ||
        len > options_.rollSize - writtenBytes_))
    {
        if (!rollFile())
            return WriteResult::Failed;
        rolled = true;
    }

    while (offset < len)
    {
        ssize_t n = ::write(
            fd_,
            logline + offset,
            len - offset
        );

        if (n > 0)
        {
            //std::cout<< "write success: " << n << '\n';
            offset += static_cast<size_t>(n);
            writtenBytes_ += static_cast<size_t>(n);
        }
        else if (n < 0 && errno == EINTR)
        {
            continue;
        }
        else if (n < 0 && (errno == ENOSPC || errno == EDQUOT))
        {
            return WriteResult::DiskFull;
        }
        else
        {
            return WriteResult::Failed;
        }
    }

    return rolled ? WriteResult::Rolled : WriteResult::Ok;
}
bool LogFile::flush()
{
    if (fd_ < 0)
        return false;

    return syncFile(fd_);
}
bool LogFile::rollFile()
{
    // std::cerr << "rollFile called, old index: "
    //       << currentFileIndex_ << '\n';
    // 1. 同步旧文件
    if (fd_ >= 0 && !syncFile(fd_))
        return false;

    // 2. 计算下一个文件索引
    const size_t newIndex =
        (currentFileIndex_ + 1) % options_.maxFiles;

    const auto newFilename = getLogFilename(newIndex);

    // 3. 打开新文件
    int newFd = open(
        newFilename.c_str(),
        O_WRONLY | O_CREAT | O_TRUNC | O_APPEND|O_CLOEXEC,
        0644
    );

    if (newFd < 0)
        return false;

    // 4. 保存旧文件描述符
    int oldFd = fd_;

    // 5. 切换到新文件
    fd_ = newFd;
    currentFileIndex_ = newIndex;
    writtenBytes_ = 0;

    // 6. 关闭旧文件
    if (oldFd >= 0)
    {
        ::close(oldFd);
    }

    // 7. 保存状态
    // 文件已经切换成功，不能因为状态文件保存失败
    // 就把本次滚动报告为失败，否则调用方可能重复处理。
    saveState();

    return true;
}

bool LogFile::loadState()
{
    std::string statePath = options_.directory + "/log.state";

    std::ifstream in(statePath);

    if (!in.is_open())
        return false;

    size_t index = 0;

    if (!(in >> index))
        return false;

    if (index >= options_.maxFiles)
        return false;

    currentFileIndex_ = index;
    return true;
}

bool LogFile::saveState()
{
    const auto tmp   = options_.directory + "/log.state.tmp";
    const auto state = options_.directory + "/log.state";
    const auto text  = std::to_string(currentFileIndex_) + "\n";

    int fd = ::open(tmp.c_str(),
    O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 
    0644);
    if (fd < 0) return false;

    bool ok = writeAll(fd, text.data(), text.size()) && ::fsync(fd) == 0;
    ::close(fd);
    if (!ok) return false;

    if (::rename(tmp.c_str(), state.c_str()) != 0) return false;

    int dfd = ::open(options_.directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    return true;
} 