/* procrun.h -- petit lanceur de commande pour les applications.
 *
 * Le modele de ce systeme : les applis « metier » (git, ffmpeg, yt-dlp,
 * unzip, rsync…) sont de vrais binaires presents dans l'image Buildroot, et
 * l'appli n'est qu'une interface tactile dessus.  Plutot que de bloquer le
 * composeur, on lance le fils en arriere-plan, sur un tube non bloquant, et
 * la boucle graphique lit la sortie a son rythme.
 *
 *   DrProc p;
 *   if (dr_proc_start(&p, "git", "log", "--oneline", "-10", NULL) == 0) ...
 *   a chaque tick : dr_proc_pump(&p);   // remplit p.log
 *   a la fin      : p.done, p.status
 *
 * Le fils recoit stdout+stderr melanges (comme un terminal).  dr_proc_stop()
 * envoie SIGTERM puis SIGKILL.  Aucun shell n'est invoque : pas
 * d'echappement a gerer, les arguments passent tels quels a execvp.
 */
#ifndef DR_PROCRUN_H
#define DR_PROCRUN_H
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/types.h>
#include <stdio.h>
#include <sys/wait.h>

#define DRPROC_LOG 6144
#define DRPROC_KEEP 4096          /* marge gardee quand le buffer se decale  */

typedef struct {
    pid_t pid;
    int   fd;                     /* tube de lecture (non bloquant)           */
    char  log[DRPROC_LOG];
    int   n;                      /* octets valides dans log                  */
    int   done, status, exitcode;
    char  cmd[192];               /* ligne de commande affichee par l'UI      */
    int   missing;                /* binaire introuvable dans $PATH           */
} DrProc;

static void dr_proc_reset(DrProc *p) { memset(p, 0, sizeof *p); p->fd = -1; }

/* Verifie que le binaire existe quelque part dans $PATH (0 = oui). */
static int dr_proc_which(const char *prog) {
    if (strchr(prog, '/')) return access(prog, X_OK) == 0 ? 0 : -1;
    const char *path = getenv("PATH");
    if (!path || !*path) path = "/usr/bin:/bin:/usr/sbin:/sbin";
    char buf[512];
    while (*path) {
        const char *c = strchr(path, ':');
        size_t l = c ? (size_t)(c - path) : strlen(path);
        if (l && l < sizeof buf - 64) {
            memcpy(buf, path, l);
            buf[l] = '/';
            snprintf(buf + l + 1, sizeof buf - l - 1, "%s", prog);
            if (access(buf, X_OK) == 0) return 0;
        }
        if (!c) break;
        path = c + 1;
    }
    return -1;
}

/* demarre une argv deja constituee (24 entrees max, NULL final facultatif). */
static int dr_proc_startv(DrProc *p, char *const argv[]) {
    dr_proc_reset(p);
    const char *av[24];
    int an = 0;
    for (int i = 0; i < 23 && argv[i]; i++) av[an++] = argv[i];
    av[an] = NULL;

    int off = 0;
    off += snprintf(p->cmd + off, sizeof p->cmd - off, "%s", av[0]);
    for (int i = 1; i < an && off < (int)sizeof p->cmd - 8; i++)
        off += snprintf(p->cmd + off, sizeof p->cmd - off, " %s", av[i]);

    if (dr_proc_which(av[0]) != 0) { p->missing = 1; p->done = 1; p->exitcode = 127; return -1; }

    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        dup2(fds[1], 1); dup2(fds[1], 2);
        close(fds[0]); close(fds[1]);
        execvp(av[0], (char *const *)av);
        _exit(127);
    }
    close(fds[1]);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    p->pid = pid; p->fd = fds[0];
    return 0;
}

/* demarre `prog, argv..., NULL`.  Retourne 0 si le fils tourne. */
static int dr_proc_start(DrProc *p, const char *prog, ...) {
    const char *va24[24];
    int an = 0;
    va_list ap;
    va_start(ap, prog);
    for (const char *s; an < 23 && (s = va_arg(ap, const char *)); ) va24[an++] = s;
    va_end(ap);
    va24[an] = NULL;
    char *av[24];
    av[0] = (char *)prog;
    for (int i = 0; i < an; i++) av[i + 1] = (char *)va24[i];
    av[an + 1] = NULL;
    return dr_proc_startv(p, av);
}

/* lit ce qui est disponible ; a appeler a chaque frame. */
static void dr_proc_pump(DrProc *p) {
    if (p->done) return;
    char tmp[1024];
    for (;;) {
        ssize_t r = read(p->fd, tmp, sizeof tmp);
        if (r > 0) {
            if (p->n + (int)r > DRPROC_LOG) {           /* glisse, on garde la fin */
                int keep = DRPROC_KEEP;
                memmove(p->log, p->log + (p->n - keep), (size_t)keep);
                p->n = keep;
            }
            memcpy(p->log + p->n, tmp, (size_t)r);
            p->n += (int)r;
            p->log[p->n] = 0;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        break;
    }
    if (p->pid > 0) {
        int st = 0;
        pid_t w = waitpid(p->pid, &st, WNOHANG);
        if (w == p->pid) {
            p->done = 1; p->status = st; p->exitcode = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            if (p->fd >= 0) { read(p->fd, tmp, sizeof tmp); close(p->fd); p->fd = -1; }
            p->pid = 0;
        }
    }
}

static void dr_proc_stop(DrProc *p) {
    if (p->pid > 0) {
        kill(p->pid, SIGTERM);
        for (int i = 0; i < 20; i++) {
            int st;
            if (waitpid(p->pid, &st, WNOHANG) == p->pid) { p->pid = 0; break; }
            usleep(10000);
        }
        if (p->pid > 0) { kill(p->pid, SIGKILL); int st; waitpid(p->pid, &st, 0); p->pid = 0; }
    }
    if (p->fd >= 0) { close(p->fd); p->fd = -1; }
    p->done = 1;
}

/* derniere ligne non vide du log (utile pour un etat court) */
static const char *dr_proc_last(DrProc *p, char *out, size_t n) {
    int i = p->n;
    while (i > 0 && p->log[i - 1] == '\n') i--;
    int j = i;
    while (j > 0 && p->log[j - 1] != '\n') j--;
    snprintf(out, n, "%.*s", i - j, p->log + j);
    return out;
}
#endif /* DR_PROCRUN_H */
