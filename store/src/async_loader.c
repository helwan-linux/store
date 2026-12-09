//async_loader.c
#include "async_loader.h"

#include <pthread.h>
#include <gtk/gtk.h>

typedef struct {
    void (*worker)(void *data);
    void (*finished)(void *data);
    void *data;
} AsyncJob;

static gboolean finish_on_main_thread(gpointer user_data)
{
    AsyncJob *job = user_data;

    if (job->finished)
        job->finished(job->data);

    g_free(job);
    return G_SOURCE_REMOVE;
}

static void *worker_thread(void *arg)
{
    AsyncJob *job = arg;

    if (job->worker)
        job->worker(job->data);

    g_idle_add(finish_on_main_thread, job);
    return NULL;
}

void async_run(void (*worker)(void *data),
               void (*finished)(void *data),
               void *data)
{
    pthread_t thread;
    AsyncJob *job = g_new0(AsyncJob, 1);

    job->worker = worker;
    job->finished = finished;
    job->data = data;

    if (pthread_create(&thread, NULL, worker_thread, job) != 0) {
        /* Could not start a thread: do the work inline rather than losing it. */
        worker_thread(job);
        return;
    }

    pthread_detach(thread);
}
