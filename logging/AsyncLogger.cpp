#include "AsyncLogger.h"
#include "LogFile.h"
#include <cstddef>
#include <deque>
#include <iostream>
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
void AsyncLogger::append(const char* logline, size_t len)
{
    if (len == 0) return;
    LockGuard lock(mutex_);
    if (!running_ || len > Buffer::kCapacity)   // 停止后或单条超长，直接丢
    {
        droppedBytes_ += len;
        return;
    }

    if (currentBuffer_->available() < len)
    {
        if (buffers_.size() >= kMaxQueuedBuffers)
        {
            droppedBytes_ += len;
            return;
        }
        buffers_.push_back(std::move(currentBuffer_));
        currentBuffer_ = nextBuffer_ ? std::move(nextBuffer_)
                                     : std::make_unique<Buffer>();
        cond_.notify();
    }

    if (!currentBuffer_->append(logline, len))   // 兜底
        droppedBytes_ += len;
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
    constexpr int  kMaxShutdownRetries = 5;
    constexpr auto kRetryInterval      = std::chrono::milliseconds(100);
    constexpr auto kForceSyncInterval  = std::chrono::seconds(3);  // 强制 fsync 间隔
    constexpr size_t kMaxPendingBuffers  = 16;// 运行期积压上限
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
        if (!newBuffer1) newBuffer1 = std::make_unique<Buffer>();
        if (!newBuffer2) newBuffer2 = std::make_unique<Buffer>();
        // ==================== 1. 收集阶段 ====================
        {
            
            LockGuard lock(mutex_);
            if (running_ && buffers_.empty() && pendingBuffers.empty())
            {
                const int waitSec =
                    dirty ? std::min<int>(flushInterval_, 1) : flushInterval_;
                cond_.waitFor(std::chrono::seconds(waitSec));
            }

            if (currentBuffer_ && currentBuffer_->length() > 0)
            {
                buffers_.push_back(std::move(currentBuffer_));
                currentBuffer_ = std::move(newBuffer1);
            }

            buffersToWrite.swap(buffers_);
            if (!nextBuffer_)
                nextBuffer_ = std::move(newBuffer2);

            stopping = !running_;
        }

        // ==================== 2. 放入待写队列 ====================
        for (auto& buffer : buffersToWrite)
        {
            if (pendingBuffers.size() >= kMaxPendingBuffers)
            {
                droppedBytes += buffer->length();
                recycleBuffer(std::move(buffer));
            }
            else
            {
                pendingBuffers.push_back(std::move(buffer));
            }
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
            auto newOffset=oldOffset;
            // std::cout << "Consumer writing: "
            //         << buffer->length() << '\n';
            auto result = output.append(
                buffer->data(),
                buffer->length(),
                newOffset
            );
            // std::cout << "LogFile result: "
            //         << (static_cast<int>(result) == 0 ? "OK" : "ERROR")
            //         << ", offset: " << newOffset
            //         << ", length: " << buffer->length()
            //         << '\n';
            if (newOffset < oldOffset || newOffset > buffer->length())
            {
                droppedBytes += buffer->length()
                              - std::min(oldOffset, buffer->length());
                recycleBuffer(std::move(pendingBuffers.front()));
                pendingBuffers.pop_front();
                continue;
            }
            buffer->advanceWriteOffset(newOffset-oldOffset);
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

                recycleBuffer(std::move(pendingBuffers.front()));
                pendingBuffers.pop_front();
                shutdownRetries = 0;
            }
            else if (result == LogFile::WriteResult::CircuitBroken)
            {
                droppedBytes += buffer->length() - buffer->writeOffset();
                recycleBuffer(std::move(pendingBuffers.front()));
                pendingBuffers.pop_front();
            }
            else
            {
                writeFailed = true;
                break;
            }
        }

        // ==================== 4. 定期强制同步 ====================
        auto now = std::chrono::steady_clock::now();
        if (dirty && (now - lastFlushTime >= kForceSyncInterval))
        {
            if (output.flush())
                dirty = false;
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
                        BufferPtr dropped = std::move(pendingBuffers.front());
                        pendingBuffers.pop_front();

                        droppedBytes += dropped->length() - dropped->writeOffset();
                        recycleBuffer(std::move(dropped));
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
    const size_t total = droppedBytes + droppedBytes_.load();
    if (total > 0)
        std::cerr << "AsyncLogger dropped bytes: " << total << '\n';
    // TODO: 将 droppedBytes 通过独立通道报告（监控/日志）
    // if (droppedBytes > 0) { ... }
}