#include "HttpRequest.h"
#include <algorithm>

HttpRequest::HttpRequest(){}
HttpRequest::~HttpRequest(){}
void HttpRequest::reset()
{
    method_.clear();
    path_.clear();
    version_.clear();
    headers_.clear();
    body_.clear();
}
static std::string toLower(const std::string& str)
{
    std::string result = str;
    std::transform(result.begin(), result.end(), result.begin(),
        [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
    return result;
}
void HttpRequest::setMethod(const std::string&method)
{
    method_=method;
}
void HttpRequest::setPath(const std::string& path)
{
    path_ = path;
}
void HttpRequest::setVersion(const std::string&version)
{
    version_=version;
}

void HttpRequest::setBody(const std::string&body)
{
    body_=body;
}
void HttpRequest::addHeader(const std::string& key,
    const std::string& value)
{
    headers_[toLower(key)] = value;
}
const std::string&HttpRequest::getMethod() const
{
    return method_;
}
const std::string&HttpRequest::getPath()const
{
    return path_;
}
const std::string& HttpRequest::getVersion() const
{
    return version_;
}
const std::string& HttpRequest::getBody() const
{
    return body_;
}
const std::string& HttpRequest::getHeader(const std::string&key)const
{   
    static const std::string empty;
    auto it=headers_.find(key);
    if(it != headers_.end())
        return it->second;
    return empty;
}
 const std::unordered_map<std::string, std::string>& HttpRequest::headers() const
{
    return headers_;
}


bool HttpRequest::hasConnectionToken(
    const std::string& target) const
{
    auto it = headers_.find("connection");

    if (it == headers_.end())
        return false;

    const std::string& value = it->second;

    size_t start = 0;

    while (start < value.size())
    {
        size_t end = value.find(',', start);

        if (end == std::string::npos)
            end = value.size();

        size_t left = start;
        size_t right = end;

        // 去除前后 SP / HTAB
        while (left < right &&
               (value[left] == ' ' || value[left] == '\t'))
            ++left;

        while (right > left &&
               (value[right - 1] == ' ' ||
                value[right - 1] == '\t'))
            --right;

        std::string token = value.substr(left, right - left);

        if (toLower(token) == target)
            return true;

        start = end + 1;
    }

    return false;
}
bool HttpRequest::keepAlive() const
{
    if (hasConnectionToken("close"))
        return false;

    if (version_ == "HTTP/1.1")
        return true;

    if (version_ == "HTTP/1.0")
        return hasConnectionToken("keep-alive");

    return false;
}
void HttpRequest::setContentLength(size_t len)
{
    contentLength_=len;
}
bool HttpRequest::hasBody()const
{
    return contentLength_>0;
}
size_t HttpRequest::contentLength() const
{
    return contentLength_;
}