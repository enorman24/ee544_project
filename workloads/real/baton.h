/* Baton passing for tracing pthread programs under Lackey.
 *
 * Lackey's log has no thread IDs and Valgrind switches threads without a
 * marker, so free-running threads cannot be attributed to agents. Here every
 * thread runs its real body, but touches traced buffers only while it holds
 * the baton; the holder prints DGC PHASE <agent> on taking it. The baton goes
 * round robin over the threads that are still running, so the interleaving
 * is a chosen quantum (one chunk per turn), not a measured schedule.
 */
#include <pthread.h>
#include <valgrind/valgrind.h>

#define MAX_THREADS 16
static pthread_mutex_t baton_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t baton_cond = PTHREAD_COND_INITIALIZER;
static int baton_turn, baton_threads, baton_done[MAX_THREADS];
static int baton_agent[MAX_THREADS];

static void baton_init(int threads, const int *agent_of_thread) {
    baton_threads = threads;
    for (int t = 0; t < threads; t++)
        baton_agent[t] = agent_of_thread[t];
}

static void baton_take(int t) {
    pthread_mutex_lock(&baton_mutex);
    while (baton_turn != t)
        pthread_cond_wait(&baton_cond, &baton_mutex);
    pthread_mutex_unlock(&baton_mutex);
    VALGRIND_PRINTF("DGC PHASE %d\n", baton_agent[t]);
}

/* Pass to the next running thread; finished = 1 retires this thread. */
static void baton_give(int t, int finished) {
    pthread_mutex_lock(&baton_mutex);
    baton_done[t] = finished;
    int next = t;
    for (int i = 1; i <= baton_threads; i++) {
        int c = (t + i) % baton_threads;
        if (!baton_done[c]) { next = c; break; }
    }
    baton_turn = next;
    pthread_cond_broadcast(&baton_cond);
    pthread_mutex_unlock(&baton_mutex);
}
