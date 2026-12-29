#ifndef _SYSTEM_INFO_H_
#define _SYSTEM_INFO_H_

#include <string>

#include "my_sysInfo.h"

// 扩充非公共信息 GetUserAgent
namespace SystemInfo {
    std::string GetUserAgent();
}

#endif // _SYSTEM_INFO_H_
