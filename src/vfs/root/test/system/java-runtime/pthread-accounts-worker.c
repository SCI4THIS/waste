#include "pthread-accounts.h"
extern "C" void *java_accounts_worker(void *pointer){return account_worker(pointer);}
