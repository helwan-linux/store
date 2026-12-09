#ifndef ASYNC_LOADER_H
#define ASYNC_LOADER_H

/*
 * Runs worker(data) in a detached thread, then finished(data) on the GTK
 * main thread. finished may be NULL.
 */
void async_run(void (*worker)(void *data),
               void (*finished)(void *data),
               void *data);

#endif
