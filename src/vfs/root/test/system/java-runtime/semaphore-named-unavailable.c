#include <semaphore.h>
int probe(void){return sem_unlink("/unsupported");}
