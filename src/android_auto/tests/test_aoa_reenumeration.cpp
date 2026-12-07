#include <stdio.h>
#include <stdlib.h>
#include "../aoa_reenumeration.h"

static void require(int condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}

int main()
{
    require(aoa_switch_action(1, AOA_EXIT_STARTED) == AOA_SWITCH_WAIT, "successful START waits");
    require(aoa_switch_action(1, AOA_EXIT_START_UNKNOWN) == AOA_SWITCH_WAIT, "ambiguous START waits");
    require(aoa_switch_action(1, AOA_EXIT_UNSUPPORTED) == AOA_SWITCH_UNSUPPORTED, "unsupported protocol ignored");
    require(aoa_switch_action(1, 3) == AOA_SWITCH_RETRY, "pre-START failure retries");
    require(aoa_switch_action(0, -1) == AOA_SWITCH_WAIT, "abnormal child exit leaves START outcome unknown");
    const int normal = 1;
    const int accessory = 2;
    const long long deadline = 5000;
    require(aoa_reenumeration_action(0, accessory, accessory, 0, 500, deadline) == AOA_REENUMERATION_READY,
            "accessory appearing before deadline succeeds");
    require(aoa_reenumeration_action(0, normal, accessory, 0, 500, deadline) == AOA_REENUMERATION_WAIT,
            "old normal-mode device keeps waiting");
    require(aoa_reenumeration_action(0, 0, accessory, 0, 4999, deadline) == AOA_REENUMERATION_WAIT,
            "temporary empty inventory keeps waiting");
    require(aoa_reenumeration_action(0, 0, accessory, 0, deadline, deadline) == AOA_REENUMERATION_FAILED,
            "deadline expires without reset loop-side effects");
    require(aoa_reenumeration_action(0, normal, accessory, 0, deadline + 1, deadline) == AOA_REENUMERATION_FAILED,
            "late normal device is not accepted");
    require(aoa_reenumeration_action(0, accessory, accessory, 0, deadline, deadline) == AOA_REENUMERATION_FAILED,
            "accessory found after deadline is not accepted");
    require(aoa_reenumeration_action(1, accessory, accessory, 0, 100, deadline) == AOA_REENUMERATION_STOPPED,
            "service stop wins over inventory");
    require(aoa_reenumeration_action(1, 0, accessory, 0, deadline, deadline) == AOA_REENUMERATION_STOPPED,
            "service stop wins at deadline");
    require(aoa_reenumeration_action(0, 0, accessory, 1, 100, deadline) == AOA_REENUMERATION_FAILED,
            "competing candidates invalidate the attempt");
    require(aoa_reenumeration_action(0, accessory, accessory, 0, -1, deadline) == AOA_REENUMERATION_FAILED,
            "clock failure cannot accept an accessory");
    puts("AOA_REENUMERATION_POLICY_OK");
    return 0;
}
