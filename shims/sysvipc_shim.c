/*
 * libsysvipc_shim.so - Userspace System V IPC (sem* + shm*) shim for stock
 * Android GKI kernels built without CONFIG_SYSVIPC (e.g. Pixel 10 Android 18
 * Kernel 6.12.92).
 *
 * - Automatically probes SYS_semget once: on kernels WITH CONFIG_SYSVIPC=y,
 *   all calls transparently forward to glibc/kernel via dlsym(RTLD_NEXT, ...).
 * - On kernels WITHOUT CONFIG_SYSVIPC (ENOSYS), emulates full cross-process
 *   semget/semop/semtimedop/semctl and shmget/shmat/shmdt/shmctl backed by
 *   /dev/shm/.mustang-sysvipc/ using PTHREAD_PROCESS_SHARED + ROBUST mutexes.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define SHIM_DIR        "/dev/shm/.mustang-sysvipc"
#define SHIM_STATE_PATH "/dev/shm/.mustang-sysvipc/state.bin"
#define SHIM_MAGIC      0x4D53564950430003ULL

#define SHM_MAX_SLOTS   256
#define SEM_MAX_SLOTS   256
#define SEM_MAX_NSEMS   32
#define LOCAL_MAX_ATT   256
#define LOCAL_MAX_UNDO  256

#ifndef IPC_64
#define IPC_64 0x0100
#endif

union shim_semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
    struct seminfo *__buf;
};

typedef struct {
    int in_use;
    int id;
    key_t key;
    size_t size;
    mode_t mode;
    uid_t uid;
    gid_t gid;
    pid_t cpid;
    pid_t lpid;
    int nattch;
    int marked_rmid;
    time_t atime;
    time_t dtime;
    time_t ctime;
} shm_slot_t;

typedef struct {
    int in_use;
    int id;
    key_t key;
    int nsems;
    mode_t mode;
    uid_t uid;
    gid_t gid;
    pid_t cpid;
    time_t otime;
    time_t ctime;
    int32_t vals[SEM_MAX_NSEMS];
    pid_t pids[SEM_MAX_NSEMS];
} sem_slot_t;

typedef struct {
    uint64_t magic;
    pthread_mutex_t lock;
    pthread_cond_t sem_cond;
    int32_t next_id;
    shm_slot_t shms[SHM_MAX_SLOTS];
    sem_slot_t sems[SEM_MAX_SLOTS];
} shim_state_t;

typedef struct {
    void *addr;
    size_t size;
    int shmid;
} local_attach_t;

typedef struct {
    int semid;
    unsigned short semnum;
    int32_t adj;
} local_undo_t;

static pthread_once_t g_probe_once = PTHREAD_ONCE_INIT;
static int g_emulate = 0;

static pthread_mutex_t g_local_lock = PTHREAD_MUTEX_INITIALIZER;
static shim_state_t *g_state = NULL;
static local_attach_t g_attaches[LOCAL_MAX_ATT];
static local_undo_t g_undos[LOCAL_MAX_UNDO];
static int g_undo_cnt = 0;
static int g_atfork_reg = 0;

static void child_after_fork(void) {
    pthread_mutex_init(&g_local_lock, NULL);
    /* POSIX: SEM_UNDO adjustments are not inherited across fork() */
    g_undo_cnt = 0;
}

static void probe_sysvipc(void) {
    int saved = errno;
    long r = syscall(SYS_semget, IPC_PRIVATE, 1, 0);
    if (r < 0 && errno == ENOSYS) {
        g_emulate = 1;
    } else {
        if (r >= 0) {
            syscall(SYS_semctl, (int)r, 0, IPC_RMID, 0);
        }
        g_emulate = 0;
    }
    errno = saved;
    if (!g_atfork_reg) {
        g_atfork_reg = 1;
        pthread_atfork(NULL, NULL, child_after_fork);
    }
}

static int need_emulate(void) {
    pthread_once(&g_probe_once, probe_sysvipc);
    return g_emulate;
}

static void state_lock(shim_state_t *st) {
    int rc = pthread_mutex_lock(&st->lock);
    if (rc == EOWNERDEAD) {
        pthread_mutex_consistent(&st->lock);
    }
}

static void state_unlock(shim_state_t *st) {
    pthread_mutex_unlock(&st->lock);
}

static shim_state_t *get_state(void) {
    pthread_mutex_lock(&g_local_lock);
    if (g_state) {
        shim_state_t *s = g_state;
        pthread_mutex_unlock(&g_local_lock);
        return s;
    }

    mkdir(SHIM_DIR, 01777);
    chmod(SHIM_DIR, 01777);

    int fd = open(SHIM_STATE_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) {
        pthread_mutex_unlock(&g_local_lock);
        return NULL;
    }
    fchmod(fd, 0666);
    flock(fd, LOCK_EX);

    struct stat stbuf;
    int need_init = 0;
    if (fstat(fd, &stbuf) != 0 || (size_t)stbuf.st_size < sizeof(shim_state_t)) {
        if (ftruncate(fd, (off_t)sizeof(shim_state_t)) != 0) {
            flock(fd, LOCK_UN);
            close(fd);
            pthread_mutex_unlock(&g_local_lock);
            return NULL;
        }
        need_init = 1;
    }

    void *p = mmap(NULL, sizeof(shim_state_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        flock(fd, LOCK_UN);
        close(fd);
        pthread_mutex_unlock(&g_local_lock);
        return NULL;
    }

    shim_state_t *st = (shim_state_t *)p;
    if (need_init || st->magic != SHIM_MAGIC) {
        memset(st, 0, sizeof(*st));

        pthread_mutexattr_t ma;
        pthread_mutexattr_init(&ma);
        pthread_mutexattr_setpshared(&ma, PTHREAD_PROCESS_SHARED);
        pthread_mutexattr_setrobust(&ma, PTHREAD_MUTEX_ROBUST);
        pthread_mutex_init(&st->lock, &ma);
        pthread_mutexattr_destroy(&ma);

        pthread_condattr_t ca;
        pthread_condattr_init(&ca);
        pthread_condattr_setpshared(&ca, PTHREAD_PROCESS_SHARED);
        pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
        pthread_cond_init(&st->sem_cond, &ca);
        pthread_condattr_destroy(&ca);

        st->next_id = 0x10000;
        __sync_synchronize();
        st->magic = SHIM_MAGIC;
    }

    flock(fd, LOCK_UN);
    close(fd);
    g_state = st;
    pthread_mutex_unlock(&g_local_lock);
    return st;
}

static void shm_file_path(int id, char *buf, size_t n) {
    snprintf(buf, n, "%s/shm_%d.bin", SHIM_DIR, id);
}

static int pid_alive(pid_t pid) {
    if (pid <= 1) return 0;
    if (kill(pid, 0) == 0) return 1;
    return errno == EPERM;
}

static void sweep_stale_shms_locked(shim_state_t *st) {
    for (int i = 0; i < SHM_MAX_SLOTS; i++) {
        shm_slot_t *s = &st->shms[i];
        if (!s->in_use || !s->marked_rmid) continue;
        if (s->nattch <= 0 || (!pid_alive(s->cpid) && !pid_alive(s->lpid))) {
            char path[128];
            shm_file_path(s->id, path, sizeof(path));
            unlink(path);
            memset(s, 0, sizeof(*s));
        }
    }
}

/* ==================== System V Shared Memory ==================== */

int shmget(key_t key, size_t size, int shmflg) {
    if (!need_emulate()) {
        typedef int (*fn_t)(key_t, size_t, int);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "shmget");
        return real_fn ? real_fn(key, size, shmflg) : -1;
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return -1;
    }

    state_lock(st);
    sweep_stale_shms_locked(st);

    if (key != IPC_PRIVATE) {
        for (int i = 0; i < SHM_MAX_SLOTS; i++) {
            shm_slot_t *s = &st->shms[i];
            if (s->in_use && !s->marked_rmid && s->key == key) {
                if ((shmflg & (IPC_CREAT | IPC_EXCL)) == (IPC_CREAT | IPC_EXCL)) {
                    state_unlock(st);
                    errno = EEXIST;
                    return -1;
                }
                if (size > s->size) {
                    state_unlock(st);
                    errno = EINVAL;
                    return -1;
                }
                int id = s->id;
                state_unlock(st);
                return id;
            }
        }
        if (!(shmflg & IPC_CREAT)) {
            state_unlock(st);
            errno = ENOENT;
            return -1;
        }
    }

    if (size == 0) {
        state_unlock(st);
        errno = EINVAL;
        return -1;
    }

    int slot = -1;
    for (int i = 0; i < SHM_MAX_SLOTS; i++) {
        if (!st->shms[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        state_unlock(st);
        errno = ENOSPC;
        return -1;
    }

    int id = st->next_id++;
    if (st->next_id <= 0 || st->next_id > 0x70000000) st->next_id = 0x10000;

    size_t aligned = (size + 4095UL) & ~4095UL;
    char path[128];
    shm_file_path(id, path, sizeof(path));
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0) {
        int e = errno;
        state_unlock(st);
        errno = e;
        return -1;
    }
    fchmod(fd, 0666);
    if (ftruncate(fd, (off_t)aligned) != 0) {
        int e = errno;
        close(fd);
        unlink(path);
        state_unlock(st);
        errno = e;
        return -1;
    }
    close(fd);

    shm_slot_t *s = &st->shms[slot];
    memset(s, 0, sizeof(*s));
    s->in_use = 1;
    s->id = id;
    s->key = key;
    s->size = aligned;
    s->mode = (mode_t)(shmflg & 0777);
    s->uid = geteuid();
    s->gid = getegid();
    s->cpid = getpid();
    s->lpid = s->cpid;
    s->ctime = time(NULL);

    state_unlock(st);
    return id;
}

void *shmat(int shmid, const void *shmaddr, int shmflg) {
    if (!need_emulate()) {
        typedef void *(*fn_t)(int, const void *, int);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "shmat");
        return real_fn ? real_fn(shmid, shmaddr, shmflg) : (void *)-1;
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return (void *)-1;
    }

    state_lock(st);
    shm_slot_t *s = NULL;
    for (int i = 0; i < SHM_MAX_SLOTS; i++) {
        if (st->shms[i].in_use && st->shms[i].id == shmid) {
            s = &st->shms[i];
            break;
        }
    }
    if (!s) {
        state_unlock(st);
        errno = EINVAL;
        return (void *)-1;
    }
    size_t sz = s->size;
    int ro = (shmflg & SHM_RDONLY) != 0;
    char path[128];
    shm_file_path(shmid, path, sizeof(path));
    int fd = open(path, (ro ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        state_unlock(st);
        errno = e;
        return (void *)-1;
    }

    void *req_addr = (void *)shmaddr;
    int mflags = MAP_SHARED;
    if (req_addr) {
        if (shmflg & SHM_RND) {
            req_addr = (void *)((uintptr_t)req_addr & ~(uintptr_t)4095UL);
        }
        mflags |= MAP_FIXED;
    }
    void *ptr = mmap(req_addr, sz, PROT_READ | (ro ? 0 : PROT_WRITE), mflags, fd, 0);
    int mmap_err = errno;
    close(fd);
    if (ptr == MAP_FAILED) {
        state_unlock(st);
        errno = mmap_err;
        return (void *)-1;
    }

    s->nattch++;
    s->lpid = getpid();
    s->atime = time(NULL);
    state_unlock(st);

    pthread_mutex_lock(&g_local_lock);
    for (int i = 0; i < LOCAL_MAX_ATT; i++) {
        if (g_attaches[i].addr == NULL) {
            g_attaches[i].addr = ptr;
            g_attaches[i].size = sz;
            g_attaches[i].shmid = shmid;
            break;
        }
    }
    pthread_mutex_unlock(&g_local_lock);
    return ptr;
}

int shmdt(const void *shmaddr) {
    if (!need_emulate()) {
        typedef int (*fn_t)(const void *);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "shmdt");
        return real_fn ? real_fn(shmaddr) : -1;
    }

    if (!shmaddr) {
        errno = EINVAL;
        return -1;
    }

    size_t sz = 0;
    int shmid = -1;
    pthread_mutex_lock(&g_local_lock);
    for (int i = 0; i < LOCAL_MAX_ATT; i++) {
        if (g_attaches[i].addr == shmaddr) {
            sz = g_attaches[i].size;
            shmid = g_attaches[i].shmid;
            g_attaches[i].addr = NULL;
            g_attaches[i].size = 0;
            g_attaches[i].shmid = -1;
            break;
        }
    }
    pthread_mutex_unlock(&g_local_lock);

    if (shmid < 0) {
        errno = EINVAL;
        return -1;
    }

    munmap((void *)shmaddr, sz);

    shim_state_t *st = get_state();
    if (st) {
        state_lock(st);
        for (int i = 0; i < SHM_MAX_SLOTS; i++) {
            shm_slot_t *s = &st->shms[i];
            if (s->in_use && s->id == shmid) {
                if (s->nattch > 0) s->nattch--;
                s->lpid = getpid();
                s->dtime = time(NULL);
                if (s->marked_rmid && s->nattch <= 0) {
                    char path[128];
                    shm_file_path(s->id, path, sizeof(path));
                    unlink(path);
                    memset(s, 0, sizeof(*s));
                }
                break;
            }
        }
        state_unlock(st);
    }
    return 0;
}

int shmctl(int shmid, int cmd, struct shmid_ds *buf) {
    if (!need_emulate()) {
        typedef int (*fn_t)(int, int, struct shmid_ds *);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "shmctl");
        return real_fn ? real_fn(shmid, cmd, buf) : -1;
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return -1;
    }

    int c = cmd & ~IPC_64;
    state_lock(st);
    shm_slot_t *s = NULL;
    for (int i = 0; i < SHM_MAX_SLOTS; i++) {
        if (st->shms[i].in_use && st->shms[i].id == shmid) {
            s = &st->shms[i];
            break;
        }
    }
    if (!s) {
        state_unlock(st);
        errno = EINVAL;
        return -1;
    }

    int rc = 0;
    switch (c) {
    case IPC_RMID:
        s->marked_rmid = 1;
        s->key = IPC_PRIVATE;
        if (s->nattch <= 0) {
            char path[128];
            shm_file_path(s->id, path, sizeof(path));
            unlink(path);
            memset(s, 0, sizeof(*s));
        }
        break;
    case IPC_STAT:
    case SHM_STAT:
        if (!buf) {
            rc = -1;
            errno = EFAULT;
        } else {
            memset(buf, 0, sizeof(*buf));
            buf->shm_perm.__key = s->key;
            buf->shm_perm.uid = s->uid;
            buf->shm_perm.gid = s->gid;
            buf->shm_perm.cuid = s->uid;
            buf->shm_perm.cgid = s->gid;
            buf->shm_perm.mode = s->mode | (s->marked_rmid ? SHM_DEST : 0);
            buf->shm_segsz = s->size;
            buf->shm_atime = s->atime;
            buf->shm_dtime = s->dtime;
            buf->shm_ctime = s->ctime;
            buf->shm_cpid = s->cpid;
            buf->shm_lpid = s->lpid;
            buf->shm_nattch = (shmatt_t)s->nattch;
        }
        break;
    case IPC_SET:
        if (buf) {
            s->mode = buf->shm_perm.mode & 0777;
            s->ctime = time(NULL);
        }
        break;
    case SHM_LOCK:
    case SHM_UNLOCK:
        rc = 0;
        break;
    default:
        rc = -1;
        errno = EINVAL;
        break;
    }
    state_unlock(st);
    return rc;
}

/* ==================== System V Semaphores ==================== */

static void undo_record(int semid, unsigned short semnum, int32_t delta) {
    if (delta == 0) return;
    pthread_mutex_lock(&g_local_lock);
    for (int i = 0; i < g_undo_cnt; i++) {
        if (g_undos[i].semid == semid && g_undos[i].semnum == semnum) {
            g_undos[i].adj += delta;
            pthread_mutex_unlock(&g_local_lock);
            return;
        }
    }
    if (g_undo_cnt < LOCAL_MAX_UNDO) {
        g_undos[g_undo_cnt].semid = semid;
        g_undos[g_undo_cnt].semnum = semnum;
        g_undos[g_undo_cnt].adj = delta;
        g_undo_cnt++;
    }
    pthread_mutex_unlock(&g_local_lock);
}

static void undo_clear_semid(int semid) {
    pthread_mutex_lock(&g_local_lock);
    int w = 0;
    for (int i = 0; i < g_undo_cnt; i++) {
        if (g_undos[i].semid != semid) {
            g_undos[w++] = g_undos[i];
        }
    }
    g_undo_cnt = w;
    pthread_mutex_unlock(&g_local_lock);
}

static void sweep_stale_sems_locked(shim_state_t *st) {
    for (int i = 0; i < SEM_MAX_SLOTS; i++) {
        sem_slot_t *s = &st->sems[i];
        if (!s->in_use || s->key != IPC_PRIVATE) continue;
        if (pid_alive(s->cpid)) continue;
        int any_alive = 0;
        for (int j = 0; j < s->nsems; j++) {
            if (pid_alive(s->pids[j])) {
                any_alive = 1;
                break;
            }
        }
        if (!any_alive) {
            memset(s, 0, sizeof(*s));
        }
    }
}

int semget(key_t key, int nsems, int semflg) {
    if (!need_emulate()) {
        typedef int (*fn_t)(key_t, int, int);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "semget");
        return real_fn ? real_fn(key, nsems, semflg) : -1;
    }

    if (nsems < 0 || nsems > SEM_MAX_NSEMS) {
        errno = EINVAL;
        return -1;
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return -1;
    }

    state_lock(st);
    sweep_stale_sems_locked(st);
    if (key != IPC_PRIVATE) {
        for (int i = 0; i < SEM_MAX_SLOTS; i++) {
            sem_slot_t *s = &st->sems[i];
            if (s->in_use && s->key == key) {
                if ((semflg & (IPC_CREAT | IPC_EXCL)) == (IPC_CREAT | IPC_EXCL)) {
                    state_unlock(st);
                    errno = EEXIST;
                    return -1;
                }
                if (nsems > s->nsems) {
                    state_unlock(st);
                    errno = EINVAL;
                    return -1;
                }
                int id = s->id;
                state_unlock(st);
                return id;
            }
        }
        if (!(semflg & IPC_CREAT)) {
            state_unlock(st);
            errno = ENOENT;
            return -1;
        }
    }

    if (nsems <= 0) {
        state_unlock(st);
        errno = EINVAL;
        return -1;
    }

    int slot = -1;
    for (int i = 0; i < SEM_MAX_SLOTS; i++) {
        if (!st->sems[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        state_unlock(st);
        errno = ENOSPC;
        return -1;
    }

    int id = st->next_id++;
    if (st->next_id <= 0 || st->next_id > 0x70000000) st->next_id = 0x10000;

    sem_slot_t *s = &st->sems[slot];
    memset(s, 0, sizeof(*s));
    s->in_use = 1;
    s->id = id;
    s->key = key;
    s->nsems = nsems;
    s->mode = (mode_t)(semflg & 0777);
    s->uid = geteuid();
    s->gid = getegid();
    s->cpid = getpid();
    s->ctime = time(NULL);

    state_unlock(st);
    return id;
}

int semtimedop(int semid, struct sembuf *sops, size_t nsops, const struct timespec *timeout) {
    if (!need_emulate()) {
        typedef int (*fn_t)(int, struct sembuf *, size_t, const struct timespec *);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "semtimedop");
        return real_fn ? real_fn(semid, sops, nsops, timeout) : -1;
    }

    if (!sops || nsops == 0) {
        errno = EINVAL;
        return -1;
    }

    struct timespec abs_ts = {0, 0};
    if (timeout) {
        if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000L) {
            errno = EINVAL;
            return -1;
        }
        clock_gettime(CLOCK_MONOTONIC, &abs_ts);
        abs_ts.tv_sec += timeout->tv_sec;
        abs_ts.tv_nsec += timeout->tv_nsec;
        if (abs_ts.tv_nsec >= 1000000000L) {
            abs_ts.tv_sec += 1;
            abs_ts.tv_nsec -= 1000000000L;
        }
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return -1;
    }

    state_lock(st);
    int waited = 0;
    for (;;) {
        sem_slot_t *s = NULL;
        for (int i = 0; i < SEM_MAX_SLOTS; i++) {
            if (st->sems[i].in_use && st->sems[i].id == semid) {
                s = &st->sems[i];
                break;
            }
        }
        if (!s) {
            state_unlock(st);
            errno = waited ? EIDRM : EINVAL;
            return -1;
        }

        int32_t tmp[SEM_MAX_NSEMS];
        for (int j = 0; j < s->nsems; j++) tmp[j] = s->vals[j];

        int can_proceed = 1;
        int nowait = 0;
        for (size_t i = 0; i < nsops; i++) {
            unsigned short num = sops[i].sem_num;
            if (num >= (unsigned short)s->nsems) {
                state_unlock(st);
                errno = EFBIG;
                return -1;
            }
            short op = sops[i].sem_op;
            if (op < 0) {
                if (tmp[num] + op < 0) {
                    can_proceed = 0;
                    if (sops[i].sem_flg & IPC_NOWAIT) nowait = 1;
                    break;
                }
                tmp[num] += op;
            } else if (op > 0) {
                if (tmp[num] + op > 32767) {
                    state_unlock(st);
                    errno = ERANGE;
                    return -1;
                }
                tmp[num] += op;
            } else {
                if (tmp[num] != 0) {
                    can_proceed = 0;
                    if (sops[i].sem_flg & IPC_NOWAIT) nowait = 1;
                    break;
                }
            }
        }

        if (can_proceed) {
            pid_t me = getpid();
            for (int j = 0; j < s->nsems; j++) s->vals[j] = tmp[j];
            for (size_t i = 0; i < nsops; i++) {
                s->pids[sops[i].sem_num] = me;
            }
            s->otime = time(NULL);
            pthread_cond_broadcast(&st->sem_cond);
            state_unlock(st);

            for (size_t i = 0; i < nsops; i++) {
                if ((sops[i].sem_flg & SEM_UNDO) && sops[i].sem_op != 0) {
                    undo_record(semid, sops[i].sem_num, -sops[i].sem_op);
                }
            }
            return 0;
        }

        if (nowait) {
            state_unlock(st);
            errno = EAGAIN;
            return -1;
        }

        waited = 1;
        int wrc;
        if (timeout) {
            wrc = pthread_cond_timedwait(&st->sem_cond, &st->lock, &abs_ts);
        } else {
            wrc = pthread_cond_wait(&st->sem_cond, &st->lock);
        }
        if (wrc == EOWNERDEAD) {
            pthread_mutex_consistent(&st->lock);
        } else if (wrc == ETIMEDOUT) {
            state_unlock(st);
            errno = EAGAIN;
            return -1;
        }
    }
}

int semop(int semid, struct sembuf *sops, size_t nsops) {
    if (!need_emulate()) {
        typedef int (*fn_t)(int, struct sembuf *, size_t);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "semop");
        return real_fn ? real_fn(semid, sops, nsops) : -1;
    }
    return semtimedop(semid, sops, nsops, NULL);
}

int semctl(int semid, int semnum, int cmd, ...) {
    int c = cmd & ~IPC_64;
    union shim_semun arg;
    memset(&arg, 0, sizeof(arg));
    if (c == SETVAL || c == GETALL || c == SETALL ||
        c == IPC_STAT || c == IPC_SET || c == IPC_INFO ||
        c == SEM_INFO || c == SEM_STAT) {
        va_list ap;
        va_start(ap, cmd);
        arg = va_arg(ap, union shim_semun);
        va_end(ap);
    }

    if (!need_emulate()) {
        typedef int (*fn_t)(int, int, int, ...);
        static fn_t real_fn = NULL;
        if (!real_fn) real_fn = (fn_t)dlsym(RTLD_NEXT, "semctl");
        return real_fn ? real_fn(semid, semnum, cmd, arg) : -1;
    }

    shim_state_t *st = get_state();
    if (!st) {
        errno = ENOMEM;
        return -1;
    }

    state_lock(st);
    sem_slot_t *s = NULL;
    for (int i = 0; i < SEM_MAX_SLOTS; i++) {
        if (st->sems[i].in_use && st->sems[i].id == semid) {
            s = &st->sems[i];
            break;
        }
    }
    if (!s) {
        state_unlock(st);
        errno = EINVAL;
        return -1;
    }

    int rc = 0;
    switch (c) {
    case IPC_RMID:
        memset(s, 0, sizeof(*s));
        pthread_cond_broadcast(&st->sem_cond);
        state_unlock(st);
        undo_clear_semid(semid);
        return 0;
    case GETVAL:
        if (semnum < 0 || semnum >= s->nsems) { rc = -1; errno = EINVAL; }
        else rc = s->vals[semnum];
        break;
    case SETVAL:
        if (semnum < 0 || semnum >= s->nsems || arg.val < 0 || arg.val > 32767) {
            rc = -1; errno = EINVAL;
        } else {
            s->vals[semnum] = arg.val;
            s->pids[semnum] = getpid();
            s->ctime = time(NULL);
            pthread_cond_broadcast(&st->sem_cond);
        }
        break;
    case GETALL:
        if (!arg.array) { rc = -1; errno = EFAULT; }
        else {
            for (int j = 0; j < s->nsems; j++) arg.array[j] = (unsigned short)s->vals[j];
        }
        break;
    case SETALL:
        if (!arg.array) { rc = -1; errno = EFAULT; }
        else {
            pid_t me = getpid();
            for (int j = 0; j < s->nsems; j++) {
                s->vals[j] = arg.array[j];
                s->pids[j] = me;
            }
            s->ctime = time(NULL);
            pthread_cond_broadcast(&st->sem_cond);
        }
        break;
    case GETPID:
        if (semnum < 0 || semnum >= s->nsems) { rc = -1; errno = EINVAL; }
        else rc = s->pids[semnum];
        break;
    case GETNCNT:
    case GETZCNT:
        rc = 0;
        break;
    case IPC_STAT:
    case SEM_STAT:
        if (!arg.buf) { rc = -1; errno = EFAULT; }
        else {
            memset(arg.buf, 0, sizeof(*arg.buf));
            arg.buf->sem_perm.__key = s->key;
            arg.buf->sem_perm.uid = s->uid;
            arg.buf->sem_perm.gid = s->gid;
            arg.buf->sem_perm.cuid = s->uid;
            arg.buf->sem_perm.cgid = s->gid;
            arg.buf->sem_perm.mode = s->mode;
            arg.buf->sem_otime = s->otime;
            arg.buf->sem_ctime = s->ctime;
            arg.buf->sem_nsems = (unsigned long)s->nsems;
        }
        break;
    case IPC_SET:
        if (arg.buf) {
            s->mode = arg.buf->sem_perm.mode & 0777;
            s->ctime = time(NULL);
        }
        break;
    default:
        rc = -1;
        errno = EINVAL;
        break;
    }

    state_unlock(st);
    return rc;
}

__attribute__((destructor))
static void shim_cleanup_on_exit(void) {
    if (!g_emulate || !g_state) return;
    shim_state_t *st = g_state;
    state_lock(st);

    /* Apply pending SEM_UNDO adjustments */
    int changed = 0;
    for (int u = 0; u < g_undo_cnt; u++) {
        if (g_undos[u].adj == 0) continue;
        for (int i = 0; i < SEM_MAX_SLOTS; i++) {
            sem_slot_t *s = &st->sems[i];
            if (s->in_use && s->id == g_undos[u].semid &&
                g_undos[u].semnum < (unsigned short)s->nsems) {
                int32_t nv = s->vals[g_undos[u].semnum] + g_undos[u].adj;
                if (nv < 0) nv = 0;
                if (nv > 32767) nv = 32767;
                s->vals[g_undos[u].semnum] = nv;
                changed = 1;
                break;
            }
        }
    }
    if (changed) pthread_cond_broadcast(&st->sem_cond);

    /* Decrement nattch for any still-attached SHM segments */
    for (int a = 0; a < LOCAL_MAX_ATT; a++) {
        if (!g_attaches[a].addr) continue;
        int shmid = g_attaches[a].shmid;
        for (int i = 0; i < SHM_MAX_SLOTS; i++) {
            shm_slot_t *s = &st->shms[i];
            if (s->in_use && s->id == shmid) {
                if (s->nattch > 0) s->nattch--;
                if (s->marked_rmid && s->nattch <= 0) {
                    char path[128];
                    shm_file_path(s->id, path, sizeof(path));
                    unlink(path);
                    memset(s, 0, sizeof(*s));
                }
                break;
            }
        }
    }
    state_unlock(st);
}
