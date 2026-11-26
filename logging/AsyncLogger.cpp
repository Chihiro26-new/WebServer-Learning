#include "AsyncLogger.h"
#include "LogFile.h"
#include <deque>
AsyncLogger::AsyncLogger(const LogFile::LogFileOptions& options,const int flushInterval)
    :logFile_(options),
    flushInterval_(flushInterval),
    thread_([this](){
        ThreadFunc();},"LoggingThread"),
    running_(false),
    currentBuffer_(std::make_unique<Buffer>()),
    nextBuffer_(std::make_unique<Buffer>()),
    cond_(mutex_)
{

} 

AsyncLogger::~AsyncLogger()
{
    if(running_)
        stop();
}
void AsyncLogger::start()
{
    running_=true;
    thread_.start();
}
void AsyncLogger::stop()
{
    {
        LockGuard lock(mutex_);
        running_=false;
    }
    cond_.notify();//唤醒线程
    thread_.join();
}
void AsyncLogger::append(const char *logline,size_t len)
{
    LockGuard lock(mutex_);
    if(!running_)
        return;
    if(currentBuffer_->available()>=len)
        currentBuffer_->append(logline, len);
    else{
        buffers_.push_back(std::move(currentBuffer_));
        if(nextBuffer_)
            currentBuffer_=std::move(nextBuffer_);
        else
            currentBuffer_=std::make_unique<Buffer>();
        currentBuffer_->append(logline,len);
        cond_.notify();
    }
}
void AsyncLogger::ThreadFunc()
{
    LogFile& output = logFile_;

    BufferPtr newBuffer1 = std::make_unique<Buffer>();
    BufferPtr newBuffer2 = std::make_unique<Buffer>();

    std::vector<BufferPtr> buffersToWrite;
    std::deque<BufferPtr> pendingBuffers;
    buffersToWrite.reserve(16);

    // 可配置参数
    constexpr int  kMaxShutdownRetries = 10;
    constexpr auto kRetryInterval      = std::chrono::milliseconds(100);
    constexpr auto kForceSyncInterval  = std::chrono::seconds(3);  // 强制 fsync 间隔

    int  shutdownRetries = 0;
    size_t droppedBytes  = 0;
    bool dirty           = false;

    auto lastFlushTime = std::chrono::steady_clock::now();

    // 缓冲区回收
    auto recycleBuffer = [&](BufferPtr buf)
    {
        if (!buf) return;
        buf->reset();               // 必须清零 writeOffset

        if (!newBuffer1)
            newBuffer1 = std::move(buf);
        else if (!newBuffer2)
            newBuffer2 = std::move(buf);
        // 否则自动释放
    };

    while (true)
    {
        bool stopping = false;

        // ==================== 1. 收集阶段 ====================
        {
            LockGuard lock(mutex_);

            if (running_ && buffers_.empty())
            {
                cond_.waitFor(std::chrono::seconds(flushInterval_));
            }

            if (currentBuffer_ && currentBuffer_->length() > 0)
            {
                buffers_.push_back(std::move(currentBuffer_));
            }

            // 准备新的 currentBuffer
            if (newBuffer1)
                currentBuffer_ = std::move(newBuffer1);
            else
                currentBuffer_ = std::make_unique<Buffer>();

            buffersToWrite.swap(buffers_);

            if (!nextBuffer_ && newBuffer2)
                nextBuffer_ = std::move(newBuffer2);

            stopping = !running_;
        }

        // ==================== 2. 放入待写队列 ====================
        for (auto& buf : buffersToWrite)
        {
            pendingBuffers.push_back(std::move(buf));
        }
        buffersToWrite.clear();

        // 停止且没有剩余数据 → 退出
        if (stopping && pendingBuffers.empty())
            break;

        // ==================== 3. 写入阶段 ====================
        bool writeFailed = false;

        while (!pendingBuffers.empty())
        {
            auto& buffer = pendingBuffers.front();
            const size_t oldOffset = buffer->writeOffset();

            auto result = output.append(
                buffer->data(),
                buffer->length(),
                buffer->writeOffset()
            );

            // 只要有数据被内核接受，就标记 dirty
            if (buffer->writeOffset() > oldOffset)
                dirty = true;

            if (result == LogFile::WriteResult::Ok ||
                result == LogFile::WriteResult::Rolled)
            {
                // 按 LogFile 实现，此时应已全部写完
                // 防御性检查（可选）
                if (!buffer->isFullyWritten())
                {
                    writeFailed = true;
                    break;
                }

                BufferPtr completed = std::move(pendingBuffers.front());
                pendingBuffers.pop_front();
                recycleBuffer(std::move(completed));

                shutdownRetries = 0;
            }
            else if (result == LogFile::WriteResult::CircuitBroken)
            {
                // 熔断：统计并丢弃
                droppedBytes += buffer->length() - buffer->writeOffset();

                BufferPtr dropped = std::move(pendingBuffers.front());
                pendingBuffers.pop_front();
                recycleBuffer(std::move(dropped));
            }
            else  // Failed / DiskFull
            {
                writeFailed = true;
                break;  // 保留当前 buffer（带 offset），下一轮继续
            }
        }

        // ==================== 4. 定期强制同步 ====================
        auto now = std::chrono::steady_clock::now();
        if (dirty && (now - lastFlushTime >= kForceSyncInterval))
        {
            if (output.flush())
            {
                dirty = false;
            }
            // 无论成功失败都更新时间，避免频繁重试 fsync
            lastFlushTime = now;
        }

        // ==================== 5. 失败退避 ====================
        if (writeFailed)
        {
            if (stopping)
            {
                ++shutdownRetries;
                if (shutdownRetries >= kMaxShutdownRetries)
                {
                    // 停止阶段重试耗尽，放弃剩余数据
                    while (!pendingBuffers.empty())
                    {
                        auto& buf = pendingBuffers.front();
                        droppedBytes += buf->length() - buf->writeOffset();
                        pendingBuffers.pop_front();
                    }
                    break;
                }
            }

            std::this_thread::sleep_for(kRetryInterval);
        }
    }

    // ==================== 6. 退出前最后同步 ====================
    if (dirty)
    {
        output.flush();
    }

    // TODO: 将 droppedBytes 通过独立通道报告（监控/日志）
    // if (droppedBytes > 0) { ... }
}