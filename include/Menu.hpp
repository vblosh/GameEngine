#pragma once

#include "Engine.hpp"

namespace ge {

class Menu {
public:
    enum class Action { None, Offline, Host, Join, Exit, Resume, Leave };

    void main(std::string error = {});
    void pause(bool host);
    void connecting(std::string address);
    Action update(const Input& input);
    void draw(std::vector<Draw>& draws, int width, int height) const;
    std::string address() const { return address_; }
    unsigned short port() const { return port_; }
    void setPort(unsigned short port);
    void setAddresses(std::vector<std::string> addresses);

private:
    enum class Page { Main, Host, Join, Connecting, Pause };

    void open(Page page);
    int itemCount() const;
    float buttonTop() const;
    Action activate();

    Page page_ = Page::Main;
    int selected_ = 0;
    int hovered_ = -1;
    bool hosting_ = false;
    bool fieldSelected_ = false;
    unsigned short port_ = 7777;
    unsigned short hostPort_ = 7777;
    std::string address_;
    std::string field_;
    std::string error_;
    std::string connectingTo_;
    std::vector<std::string> hostAddresses_;
};

}
