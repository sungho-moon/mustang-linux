/*
 * mustang-aoc-micd.c - On-demand Pixel 10 Pro XL (mustang) AOC internal mic -> PipeWire FIFO daemon.
 * Opens hw:0,8 (EP1 capture) and enables EP1 TX Mixer INTERNAL_MIC_TX ONLY while PipeWire actively reads.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct _snd_pcm snd_pcm_t;
typedef struct _snd_ctl snd_ctl_t;
typedef struct _snd_ctl_elem_id snd_ctl_elem_id_t;
typedef struct _snd_ctl_elem_info snd_ctl_elem_info_t;
typedef struct _snd_ctl_elem_value snd_ctl_elem_value_t;
typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;

extern int snd_ctl_open(snd_ctl_t **ctl, const char *name, int mode);
extern int snd_ctl_close(snd_ctl_t *ctl);
extern void snd_ctl_elem_id_set_interface(snd_ctl_elem_id_t *obj, int val);
extern void snd_ctl_elem_id_set_name(snd_ctl_elem_id_t *obj, const char *val);
extern void snd_ctl_elem_info_set_id(snd_ctl_elem_info_t *obj, const snd_ctl_elem_id_t *ptr);
extern int snd_ctl_elem_info(snd_ctl_t *ctl, snd_ctl_elem_info_t *info);
extern void snd_ctl_elem_info_get_id(const snd_ctl_elem_info_t *obj, snd_ctl_elem_id_t *ptr);
extern void snd_ctl_elem_value_set_id(snd_ctl_elem_value_t *obj, const snd_ctl_elem_id_t *ptr);
extern int snd_ctl_elem_read(snd_ctl_t *ctl, snd_ctl_elem_value_t *data);
extern int snd_ctl_elem_write(snd_ctl_t *ctl, snd_ctl_elem_value_t *data);
extern void snd_ctl_elem_value_set_boolean(snd_ctl_elem_value_t *obj, unsigned int idx, long val);
extern void snd_ctl_elem_value_set_integer(snd_ctl_elem_value_t *obj, unsigned int idx, long val);

extern int snd_pcm_open(snd_pcm_t **pcm, const char *name, int stream, int mode);
extern int snd_pcm_close(snd_pcm_t *pcm);
extern int snd_pcm_set_params(snd_pcm_t *pcm, int format, int access, unsigned int channels,
                              unsigned int rate, int soft_resample, unsigned int latency);
extern int snd_pcm_get_params(snd_pcm_t *pcm, snd_pcm_uframes_t *buffer_size, snd_pcm_uframes_t *period_size);
extern snd_pcm_sframes_t snd_pcm_readi(snd_pcm_t *pcm, void *buffer, snd_pcm_uframes_t size);
extern int snd_pcm_recover(snd_pcm_t *pcm, int err, int silent);

#define SND_CTL_ELEM_IFACE_MIXER 2
#define SND_PCM_STREAM_CAPTURE   1
#define SND_PCM_FORMAT_S16_LE    2
#define SND_PCM_ACCESS_RW_INTERLEAVED 3

static volatile sig_atomic_t g_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int set_mixer_ctl(const char *name, int is_bool, long val) {
    snd_ctl_t *ctl = NULL;
    if (snd_ctl_open(&ctl, "hw:0", 0) < 0) return -1;
    unsigned char eid[256];
    unsigned char einfo[512];
    unsigned char eval[2048];
    memset(eid, 0, sizeof(eid));
    memset(einfo, 0, sizeof(einfo));
    memset(eval, 0, sizeof(eval));
    snd_ctl_elem_id_set_interface((snd_ctl_elem_id_t *)eid, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name((snd_ctl_elem_id_t *)eid, name);
    snd_ctl_elem_info_set_id((snd_ctl_elem_info_t *)einfo, (snd_ctl_elem_id_t *)eid);
    int rc = snd_ctl_elem_info(ctl, (snd_ctl_elem_info_t *)einfo);
    if (rc == 0) {
        snd_ctl_elem_info_get_id((snd_ctl_elem_info_t *)einfo, (snd_ctl_elem_id_t *)eid);
        snd_ctl_elem_value_set_id((snd_ctl_elem_value_t *)eval, (snd_ctl_elem_id_t *)eid);
        rc = snd_ctl_elem_read(ctl, (snd_ctl_elem_value_t *)eval);
        if (rc == 0) {
            if (is_bool)
                snd_ctl_elem_value_set_boolean((snd_ctl_elem_value_t *)eval, 0, val);
            else
                snd_ctl_elem_value_set_integer((snd_ctl_elem_value_t *)eval, 0, val);
            rc = snd_ctl_elem_write(ctl, (snd_ctl_elem_value_t *)eval);
        }
    }
    snd_ctl_close(ctl);
    return rc;
}

int main(int argc, char **argv) {
    const char *fifo_path = (argc > 1) ? argv[1] : "/run/mustang-gui/aoc-mic.fifo";
    long soft_gain_db = (argc > 2) ? strtol(argv[2], NULL, 10) : 12;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    struct stat st;
    if (stat(fifo_path, &st) != 0 || !S_ISFIFO(st.st_mode)) {
        unlink(fifo_path);
        if (mkfifo(fifo_path, 0666) < 0 && errno != EEXIST) {
            perror("mkfifo");
            return 1;
        }
    }
    chmod(fifo_path, 0666);
    set_mixer_ctl("EP1 TX Mixer INTERNAL_MIC_TX", 1, 0);

    fprintf(stderr, "mustang-aoc-micd: ready (fifo=%s, gain=%lddB, hw:0,8 48kHz 1ch S16LE)\n",
            fifo_path, soft_gain_db);
    fflush(stderr);

    int16_t buf[9600];

    while (g_running) {
        int fd = open(fifo_path, O_WRONLY);
        if (fd < 0) {
            if (errno == EINTR) continue;
            usleep(200000);
            continue;
        }
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);

        struct pollfd pfd = { .fd = fd, .events = POLLOUT };
        int pr = poll(&pfd, 1, 50);
        if (pr <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            close(fd);
            usleep(50000);
            continue;
        }

        int rc1 = set_mixer_ctl("EP1 TX Mixer INTERNAL_MIC_TX", 1, 1);
        int rc2 = set_mixer_ctl("MIC Record Soft Gain (dB)", 0, soft_gain_db);

        snd_pcm_t *pcm = NULL;
        int rc = snd_pcm_open(&pcm, "hw:0,8", SND_PCM_STREAM_CAPTURE, 0);
        if (rc == 0) {
            rc = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                    1, 48000, 0, 40000);
        }
        if (rc != 0) {
            fprintf(stderr, "mustang-aoc-micd: pcm open/setup failed rc=%d\n", rc);
            fflush(stderr);
            if (pcm) snd_pcm_close(pcm);
            set_mixer_ctl("EP1 TX Mixer INTERNAL_MIC_TX", 1, 0);
            close(fd);
            usleep(500000);
            continue;
        }

        snd_pcm_uframes_t bsz = 0, psz = 0;
        snd_pcm_get_params(pcm, &bsz, &psz);
        /* AOC audio_capture0 requires >=2400-frame reads to avoid -EIO; use max(psz, 2400) */
        snd_pcm_uframes_t read_frames = (psz >= 2400) ? psz : 2400;
        if (read_frames > 9600) read_frames = 9600;

        fprintf(stderr, "mustang-aoc-micd: active (ctl=%d,%d buf=%lu period=%lu read=%lu)\n",
                rc1, rc2, bsz, psz, read_frames);
        fflush(stderr);

        uint64_t last_write_ms = now_ms();
        while (g_running) {
            snd_pcm_sframes_t got = snd_pcm_readi(pcm, buf, read_frames);
            if (got < 0) {
                int r = snd_pcm_recover(pcm, (int)got, 1);
                if (r < 0) {
                    fprintf(stderr, "mustang-aoc-micd: pcm readi err=%ld\n", got);
                    fflush(stderr);
                    break;
                }
                continue;
            }
            if (got <= 0) continue;

            const uint8_t *ptr = (const uint8_t *)buf;
            size_t rem = (size_t)got * sizeof(int16_t);
            int broken = 0;
            while (rem > 0 && g_running) {
                ssize_t w = write(fd, ptr, rem);
                if (w > 0) {
                    ptr += w;
                    rem -= (size_t)w;
                    last_write_ms = now_ms();
                } else if (w < 0 && errno == EINTR) {
                    continue;
                } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    if (now_ms() - last_write_ms > 1500) {
                        broken = 2;
                        break;
                    }
                    struct pollfd wp = { .fd = fd, .events = POLLOUT };
                    poll(&wp, 1, 20);
                    if (wp.revents & (POLLERR | POLLHUP)) {
                        broken = 1;
                        break;
                    }
                    break;
                } else {
                    broken = 1;
                    break;
                }
            }
            if (broken) {
                fprintf(stderr, "mustang-aoc-micd: stop reason=%d errno=%d -> AOC mic sleeping\n",
                        broken, errno);
                fflush(stderr);
                break;
            }
        }

        snd_pcm_close(pcm);
        set_mixer_ctl("EP1 TX Mixer INTERNAL_MIC_TX", 1, 0);
        close(fd);
        usleep(100000);
    }

    set_mixer_ctl("EP1 TX Mixer INTERNAL_MIC_TX", 1, 0);
    return 0;
}
