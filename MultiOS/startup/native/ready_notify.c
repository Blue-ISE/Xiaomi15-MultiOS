/*
 * Xiaomi15-MultiOS
 * Copyright 2026 Xiaomi15-MultiOS Contributors
 *
 * Original project:
 * https://github.com/Blue-ISE/Xiaomi15-MultiOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ready_notify.h"
#include "../../storage/native/production_slot.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef __BIONIC__
#include <selinux/selinux.h>
#include <sys/system_properties.h>
#endif

static int refuse(char *why,size_t n,const char *message) {
    if (why && n) snprintf(why,n,"%s",message);
    return -1;
}

int multios_ready_notify(char *why,size_t n) {
#ifdef __BIONIC__
    if (getuid() || geteuid()) return refuse(why,n,"ready notifier requires root UID/EUID");
    if (security_getenforce()!=1) return refuse(why,n,"ready notifier requires SELinux enforcing");
    char *context=NULL;
    int got=getcon(&context);
    int exact=!got && context && !strcmp(context,"u:r:vendor_multios_thin:s0");
    freecon(context);
    if (!exact) return refuse(why,n,"ready notifier requires fixed vendor domain");
    char value[PROP_VALUE_MAX]={0};
    if (__system_property_get("ro.property_service.version",value)!=1 || strcmp(value,"2"))
        return refuse(why,n,"ready notifier requires property service protocol 2");
    memset(value,0,sizeof(value));
    int length=__system_property_get(MULTIOS_PRODUCTION_READY_PROPERTY,value);
    if (!((length==0 && !value[0]) || (length==1 && !strcmp(value,"0"))))
        return refuse(why,n,"ready notifier refuses existing or malformed ready state");
    if (__system_property_set(MULTIOS_PRODUCTION_READY_PROPERTY,"1"))
        return refuse(why,n,"ready notification unconfirmed; property may already be set");
    return 0;
#else
    return refuse(why,n,"ready notifier requires Bionic property service");
#endif
}
