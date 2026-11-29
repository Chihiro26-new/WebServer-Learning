#pragma once
#include "noncopyable.h"
#include <string>

/**
 * @brief 日志文件管理模块
 *
 * 负责日志文件的底层生命周期管理，包括：
 * 1. 日志文件的初始化与打开。
 * 2. 日志数据的完整写入，处理部分写入和 EINTR。
 * 3. 根据文件大小进行日志滚动（Rolling）。
 * 4. 管理多个日志文件，实现循环复用。
 * 5. 保存和恢复日志文件状态。
 * 6. 将文件数据同步到磁盘，增强日志持久性。
 * 7. 在连续写入失败时提供故障计数与熔断机制。
 *
 * 本模块不负责日志格式化、日志级别管理以及多线程缓冲区调度。
 * 这些工作由上层 AsyncLogger 等模块负责。
 *
 * 设计定位：
 * LogFile 是底层文件写入组件，采用文件描述符进行 I/O 操作，
 * 由调用者负责协调并发访问。
 *
 * 注意：
 * - 本类不保证线程安全。
 * - append() 返回的 WriteResult 用于区分不同写入结果。
 * - 文件滚动过程中需要保证文件状态的一致性。
 */
class LogFile : noncopyable
{
public:
    /**
     * @brief 日志文件配置参数
     */
    struct LogFileOptions
    {
        size_t rollSize = 100 * 1024 * 1024; // 单个日志文件滚动阈值，默认100MB
        size_t maxFiles = 5;                 // 最大日志文件数量
        std::string directory = "./logs";   // 日志文件存储目录
        std::string basename = "WerServer_";// 日志文件基础名称
    };


    enum class WriteResult
    {
        Ok,             // 正常写入，未触发文件滚动
        Rolled,         // 本次写入触发文件滚动，且写入成功
        Failed,         // 写入失败或文件打开失败
        DiskFull,       // 磁盘空间不足
        CircuitBroken   // 处于故障熔断状态，拒绝写入
    };
    LogFile();

    /**
     * @brief 使用指定配置构造日志文件管理器
     * @param options 日志文件配置参数
     */
    explicit LogFile(const LogFileOptions& options);

    ~LogFile();

    /**
     * @brief 追加日志数据
     *
     * 将指定长度的数据写入当前日志文件。
     * 如果写入后超过滚动阈值，则触发日志文件滚动。
     *
     * @param logline 待写入的数据
     * @param len 数据长度
     * @param offset 输出参数，记录本次写入在文件中的起始偏移量
     * @return WriteResult 本次写入结果
     *
     * 注意：
     * - 需要处理部分写入和 EINTR。
     * - 写入失败时应根据错误类型进行区分。
     * - 文件滚动和写入需要保持状态一致性。
     */
    WriteResult append(
        const char* logline,
        size_t len,
        size_t& offset
    );

    /**
     * @brief 同步当前日志文件
     *
     * 将用户态或内核缓存中的文件数据同步到磁盘。
     *
     * @return true 同步成功
     * @return false 同步失败
     */
    bool flush();

    /**
     * @brief 获取当前日志文件索引
     */
    size_t currentIndex() const { return currentFileIndex_; }

    /**
     * @brief 获取当前日志文件已写入字节数
     */
    size_t writtenBytes() const { return writtenBytes_; }

    /**
     * @brief 获取当前日志文件名称
     */
    std::string currentFilename() const;

    /**
     * @brief 设置连续写入失败次数
     *
     * 用于故障恢复、测试或外部状态管理。
     */
    void setFailCount(int count)
    {
        failCount_ = count;
    }

private:
    /**
     * @brief 初始化日志文件管理器
     *
     * 完成目录创建、状态恢复以及文件打开等操作。
     */
    void initialize();

    /**
     * @brief 创建日志存储目录
     */
    void createDirectory();

    /**
     * @brief 打开当前日志文件
     */
    bool openFile();

    /**
     * @brief 执行日志文件滚动
     *
     * 切换到下一个日志文件索引，
     * 根据配置实现日志文件循环复用。
     */
    bool rollFile();

    /**
     * @brief 关闭当前日志文件
     */
    bool closeFile();

    /**
     * @brief 从持久化状态文件中恢复日志状态
     */
    bool loadState();

    /**
     * @brief 保存当前日志状态
     */
    bool saveState();

    /**
     * @brief 根据索引生成日志文件名称
     * @param index 日志文件索引
     * @return 对应的日志文件路径
     */
    std::string getLogFilename(size_t index) const;

    /**
     * @brief 完整写入指定长度的数据
     *
     * 处理 write() 可能出现的：
     * - 部分写入
     * - EINTR 中断
     * - 写入失败
     *
     * @param fd 文件描述符
     * @param data 待写入数据
     * @param len 数据长度
     * @return true 数据完整写入
     * @return false 写入失败
     */
    static bool writeAll(int fd, const char* data, size_t len);

    /**
     * @brief 同步文件数据
     *
     * 将文件数据同步到磁盘，处理系统调用中断。
     *
     * @param fd 文件描述符
     * @return true 同步成功
     * @return false 同步失败
     */
    static bool syncFile(int fd);

private:
    LogFileOptions options_;       // 日志文件配置

    int fd_ = -1;                  // 当前日志文件描述符
    int failCount_ = 0;            // 连续写入失败次数

    size_t writtenBytes_ = 0;      // 当前文件已写入字节数
    size_t currentFileIndex_ = 0;  // 当前日志文件索引
};
