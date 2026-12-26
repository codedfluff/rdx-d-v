/* whoami - the name of the account that is working here ("system" where there are none) */
#include "accounts.h"

int main(void) {
    char room[32];
    puts(account_name(user_id(), room));
    return 0;
}
