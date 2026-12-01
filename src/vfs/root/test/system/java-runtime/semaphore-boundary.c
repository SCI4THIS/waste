#include <semaphore.h>
int probe(sem_t *sem){return sem_post(sem);}
