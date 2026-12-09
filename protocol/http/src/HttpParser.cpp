#include "HttpParser.h"
#include "Buffer.h"
#include <string>
#include <charconv>
bool HttpParser::isValidMethod(const std::string& method)
{
    if(method.empty())
        return false;

    for(unsigned char ch : method)
    {
        if(!std::isalnum(ch) &&
           std::string("!#$%&'*+-.^_`|~").find(ch)
               == std::string::npos)
        {
            return false;
        }
    }

    return true;
}
bool HttpParser::isValidHeaderName(const std::string& name)
{
    if(name.empty())
        return false;

    for(unsigned char ch : name)
    {
        if(!std::isalnum(ch) &&
           std::string("!#$%&'*+-.^_`|~").find(ch)
               == std::string::npos)
        {
            return false;
        }
    }

    return true;
}
bool HttpParser::isValidVersion(const std::string& version)
{
    return version == "HTTP/1.0" ||
           version == "HTTP/1.1";
}

bool HttpParser::isValidHeaderValue(const std::string& value)
{
    for(unsigned char ch : value)
    {
        // 拒绝 CR、LF 和其他不允许的控制字符
        if((ch < 0x20 && ch != '\t') || ch == 0x7f)
            return false;
    }

    return true;
}
bool HttpParser::isValidRequestTarget(const std::string& target)
{
    if(target.empty())
        return false;

    for(unsigned char ch : target)
    {
        // 拒绝空格和控制字符
        if(ch <= 0x20 || ch == 0x7f)
            return false;
    }

    return true;
}

ParseResult HttpParser::parseRequestLine(
        Buffer& buffer,
        HttpRequest& request)
{
    std::string line;
    // Buffer里面没有完整一行
    ParseResult result = getLine(buffer, line);
    if(result != ParseResult::Done)
        return result;

    if(splitRequestLine(line,request))
    {
        return ParseResult::Done;
    }

    return ParseResult::Error;
}

bool HttpParser::parseContentLength(HttpRequest& request)
{
    auto it = request.headers().find("content-length");

    if(it == request.headers().end())
    {
        request.setContentLength(0);
        return true;
    }

    const std::string& value = it->second;

    if(value.empty())
        return false;

    size_t length = 0;

    auto [ptr, ec] = std::from_chars(
        value.data(),
        value.data() + value.size(),
        length
    );

    if(ec != std::errc{} ||
       ptr != value.data() + value.size())
    {
        return false;
    }

    request.setContentLength(length);
    return true;
}


ParseResult HttpParser::parseHeader(
        Buffer& buffer,
        HttpRequest& request)
{
    std::string line;

    ParseResult result = getLine(buffer, line);

    if(result != ParseResult::Done)
        return result;
    /*
        HTTP:
        
        Header1\r\n
        Header2\r\n
        \r\n

        空行表示header结束
    */
    if(line.empty())
    {
        if(!parseContentLength(request))
            return ParseResult::Error;
        return ParseResult::Done;
    }

    if(splitHeader(line,request))
    {
        // 一个header解析完成
        // 但是header阶段没有结束
        return ParseResult::Continue;
    }


    return ParseResult::Error;
}

ParseResult HttpParser::parseBody(
    Buffer& buffer,
    HttpRequest& request)
{
    size_t contentLength = request.contentLength();

    // 数据还没有接收完整
    if(buffer.readableBytes() < contentLength)
    {
        return ParseResult::NeedMoreData;
    }

    // 读取指定长度的消息体
    std::string body(buffer.peek(), contentLength);

    buffer.retrieve(contentLength);

    request.setBody(std::move(body));
    return ParseResult::Done;
}


ParseResult HttpParser::getLine(
    Buffer& buffer,
    std::string& line)
{
    const char* start = buffer.peek();
    size_t len = buffer.readableBytes();

    for(size_t i = 0; i + 1 < len; i++)
    {
        if(start[i] == '\r' &&
           start[i + 1] == '\n')
        {
            if(i > kMaxLineSize)
                return ParseResult::Error;

            line.assign(start, i);
            buffer.retrieve(i + 2);

            return ParseResult::Done;
        }
    }

    if(len > kMaxLineSize)
        return ParseResult::Error;

    return ParseResult::NeedMoreData;
}


bool HttpParser::splitRequestLine(
    const std::string& line,
    HttpRequest& request)
{
    // GET /index.html HTTP/1.1
    //
    //        p1       p2
    //        ↓        ↓

    const size_t p1 = line.find(' ');

    if(p1 == std::string::npos || p1 == 0)
        return false;

    const size_t p2 = line.find(' ', p1 + 1);

    if(p2 == std::string::npos || p2 == p1 + 1)
        return false;

    // Version 不能为空
    if(p2 + 1 >= line.size())
        return false;

    std::string method = line.substr(0, p1);

    std::string path = line.substr(
        p1 + 1,
        p2 - p1 - 1
    );

    std::string version = line.substr(p2 + 1);

    // 检查各部分是否合法
    if(!isValidMethod(method))
        return false;

    if(!isValidVersion(version))
        return false;

    // 验证通过后再保存
    request.setMethod(method);
    request.setPath(path);
    request.setVersion(version);

    return true;
}
bool HttpParser::splitHeader(
    const std::string& line,
    HttpRequest& request)
{
    auto pos = line.find(':');

    if(pos == std::string::npos || pos == 0)
        return false;

    std::string key = line.substr(0, pos);
    std::string value = line.substr(pos + 1);

    // 检查 Header Name 是否合法
    if(!isValidHeaderName(key))
        return false;

    // 去掉 value 首尾的 SP 和 HTAB
    size_t start = value.find_first_not_of(" \t");

    if(start == std::string::npos)
    {
        value.clear();
    }
    else
    {
        size_t end = value.find_last_not_of(" \t");
        value = value.substr(start, end - start + 1);
    }
    if(!isValidHeaderValue(value))
        return false;
    request.addHeader(key, value);

    return true;
}