#pragma once
#include "HttpRequest.h"
class Buffer;
enum class ParseResult
{
    Continue,       //当前解析成功，还没结束
    Done,           //当前阶段完成
    NeedMoreData,   //等待更多TCP数据
    Error           //协议错误
};
class HttpParser
{
public:
    ParseResult parseRequestLine(Buffer& buffer,HttpRequest&request);
    ParseResult parseHeader(Buffer& buffer,HttpRequest& request);
    ParseResult parseBody(Buffer& buffer,HttpRequest& request);
    
private:
    static constexpr size_t kMaxLineSize = 8192;
    /*grammar parse*/
    bool isValidMethod(const std::string& method);
    bool isValidVersion(const std::string& version);
    bool isValidHeaderName(const std::string& name);
    bool isValidHeaderValue(const std::string& value);
    bool isValidRequestTarget(const std::string& target);

    bool parseContentLength(HttpRequest& request);
    ParseResult getLine(Buffer& buffer,std::string& line);// 获取一行数据
    bool splitRequestLine(const std::string& line,HttpRequest& request);// 解析请求行
    bool splitHeader(const std::string& line,HttpRequest& request);// 解析请求头
};