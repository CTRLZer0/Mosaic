#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#ifndef MOSAIC_SOCKLEN_T_DEFINED
#define MOSAIC_SOCKLEN_T_DEFINED
typedef int socklen_t;
#endif

#ifndef MOSAIC_SA_FAMILY_T_DEFINED
#define MOSAIC_SA_FAMILY_T_DEFINED
typedef ADDRESS_FAMILY sa_family_t;
#endif
