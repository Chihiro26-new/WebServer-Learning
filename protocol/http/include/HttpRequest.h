#pragma once
#include <string>
#include <unordered_map>
/*保存解析后的 HTTP 请求信息*/
class HttpRequest
{
public:
    HttpRequest();
    ~HttpRequest();
    void reset();
    void setContentLength(size_t len);
    void setMethod(const std::string&method);
    void setPath(const std::string& path);
    void setVersion(const std::string&version);
    void setBody(const std::string&body);
    void addHeader(const std::string& key,const std::string& value);
    const std::string& getHeader(const std::string&key)const;
    bool keepAlive() const;//判断长链接
    bool hasBody() const;
    bool hasConnectionToken(const std::string&target)const;
    const std::string& getMethod() const;
    const std::string& getPath() const;
    const std::string& getVersion() const;
    const std::string& getBody() const;
    size_t contentLength() const;
    const std::unordered_map<std::string, std::string>& headers() const;

private:
    size_t headerBytes_ = 0;
    static constexpr size_t kMaxHeaderSize = 32 * 1024;
    
    size_t contentLength_ = 0;
    std::string method_;
    std::string path_;
    std::string version_;
    std::unordered_map<std::string,std::string> headers_;
    std::string body_;
};