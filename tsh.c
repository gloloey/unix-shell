/* 
 * tsh - Make your own shell
 * 
 * <Gabriel Loloey>
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ctype.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>

// #ifndef sigset_t
// typedef unsigned long sigset_t;
// #endif
// #include <asm-generic/signal.h>

// #ifndef _STRUCT_SIGACTION
// #define _STRUCT_SIGACTION
// struct sigaction {
//     void     (*sa_handler)(int);
//     sigset_t   sa_mask;
//     int        sa_flags;
// };
// #endif

/* Misc manifest constants */
#define MAXLINE    1024   /* max line size */
#define MAXARGS     128   /* max args on a command line */
#define MAXJOBS      16   /* max jobs at any point in time */
#define MAXJID    1<<16   /* max job ID */

/* Job states */
#define UNDEF 0 /* undefined */
#define FG 1    /* running in foreground */
#define BG 2    /* running in background */
#define ST 3    /* stopped */

/* 
 * Jobs states: FG (foreground), BG (background), ST (stopped)
 * Job state transitions and enabling actions:
 *     FG -> ST  : ctrl-z
 *     ST -> FG  : fg command
 *     ST -> BG  : bg command
 *     BG -> FG  : fg command
 * At most 1 job can be in the FG state.
 */

/* Global variables */
extern char **environ;      /* defined in libc */
char prompt[] = "tsh> ";    /* command line prompt (DO NOT CHANGE) */
int verbose = 0;            /* if true, print additional output */
int nextjid = 1;            /* next job ID to allocate */
char sbuf[MAXLINE];         /* for composing sprintf messages */

struct job_t {              /* The job struct */
    pid_t pid;              /* job PID */
    int jid;                /* job ID [1, 2, ...] */
    int state;              /* UNDEF, BG, FG, or ST */
    char cmdline[MAXLINE];  /* command line */
};
struct job_t jobs[MAXJOBS]; /* The job list */
/* End global variables */


/* Function prototypes */

/* Here are the functions that you will implement */
void eval(char *cmdline);
int builtin_cmd(char **argv);
void do_bgfg(char **argv);
void waitfg(pid_t pid);

void sigchld_handler(int sig);
void sigtstp_handler(int sig);
void sigint_handler(int sig);

/* Here are helper routines that we've provided for you */
int parseline(const char *cmdline, char **argv); 
void sigquit_handler(int sig);

void clearjob(struct job_t *job);
void initjobs(struct job_t *jobs);
int maxjid(struct job_t *jobs); 
int addjob(struct job_t *jobs, pid_t pid, int state, char *cmdline);
int deletejob(struct job_t *jobs, pid_t pid); 
pid_t fgpid(struct job_t *jobs);
struct job_t *getjobpid(struct job_t *jobs, pid_t pid);
struct job_t *getjobjid(struct job_t *jobs, int jid); 
int pid2jid(pid_t pid); 
void listjobs(struct job_t *jobs);

void usage(void);
void unix_error(char *msg);
void app_error(char *msg);
typedef void handler_t(int);
handler_t *Signal(int signum, handler_t *handler);

/*
 * main - The shell's main routine 
 */
int main(int argc, char **argv) 
{
    char c;
    char cmdline[MAXLINE];
    int emit_prompt = 1; /* emit prompt (default) */

    /* Redirect stderr to stdout (so that driver will get all output
     * on the pipe connected to stdout) */
    if (dup2(1, 2) < 0) {
        unix_error("dup2 error");
    }

    /* Parse the command line */
    while ((c = getopt(argc, argv, "hvp")) != EOF) {
        switch (c) {
        case 'h':             /* print help message */
            usage();
	    break;
        case 'v':             /* emit additional diagnostic info */
            verbose = 1;
	    break;
        case 'p':             /* don't print a prompt */
            emit_prompt = 0;  /* handy for automatic testing */
	    break;
	default:
            usage();
	}
    }

    /* Install the signal handlers */

    /* These are the ones you will need to implement */
    Signal(SIGINT,  sigint_handler);   /* ctrl-c */
    Signal(SIGTSTP, sigtstp_handler);  /* ctrl-z */
    Signal(SIGCHLD, sigchld_handler);  /* Terminated or stopped child */

    /* This one provides a clean way to kill the shell */
    Signal(SIGQUIT, sigquit_handler); 

    /* Initialize the job list */
    initjobs(jobs);

    /* Execute the shell's read/eval loop */
    while (1) {

	if (emit_prompt) {
	    printf("tsh> ");
	    fflush(stdout);
	}
    //reasd comm line
	if (fgets(cmdline, MAXLINE, stdin) == NULL) {
        if (feof(stdin)) {
            fflush(stdout);
            exit(0);    // ← immediate exit on EOF (!)
        }
        // else fai un true read error
        perror("fgets");
        exit(1);
    }

	/* Evaluate the command line */
	eval(cmdline);
	fflush(stdout);
	fflush(stdout);
    } 

    exit(0); /* control never reaches here */
}
  
/* 
 * eval - Evaluates the command line that the user has just typed in
 * 
 * The function performs the following steps:
 * 1. Parses the command line into program name and arguments
 * 2. Determines if it's a built-in command and executes it directly if it is
 * 3. Otherwise, it forks a child process to execute the program
 * 4. For foreground jobs, waits for completion
 * 5. For background jobs, prints job information and continues
 *
 * Critical race condition handling:
 * - Blocks SIGCHLD signals before fork to prevent the child from being
 *   reaped before it's added to the jobs list
 * - Unblocks signals after adding the child to the jobs list
 * - Child process unblocks signals before executing the program
 */
void eval(char *cmdline) 
{
    char *argv[MAXARGS]; // Argument list execve()
    char buf[MAXLINE];   // Holds modified command line
    int bg;              // int to record for bg
    pid_t pid;           // process id
    sigset_t mask;       // Signal set to block certain signals

    strcpy(buf, cmdline);
    bg = parseline(buf, argv);

    // ignore empty lines 
    if (argv[0] == NULL)
        return;

    // if command is not built-in command
    if (!builtin_cmd(argv)){
        // Block SIGCHILD to prevent race condition
        if (sigemptyset(&mask) < 0) {
            unix_error("sigemptyset error");
        }
        if (sigaddset(&mask, SIGCHLD) < 0) {
            unix_error("sigaddset error");
        }
        if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0) {
            unix_error("sigprocmask error");
        } 

        // child runs
        if ((pid = fork()) < 0) {
            unix_error("fork error");
        } else if (pid == 0) { // Child process
            if (sigprocmask(SIG_UNBLOCK, &mask, NULL) < 0) {
                unix_error("sigprocmask error");
            }
            // Set child's group id to its own PID to avoid ctrl-c/z affecting all processes
            if (setpgid(0, 0) < 0) {
                unix_error("setpgid error");
            }

            // Execute the program
            if (execve(argv[0], argv, environ) < 0) {
                printf("%s: Command not found.\n", argv[0]);
                exit(0);
            }
        } else { // Parent process
            if (!bg) { // Foreground job
                if (!addjob(jobs, pid, FG, cmdline)) {
                    printf("Failed to add foreground job\n");
                    // Clean up by killing the child process
                    kill(pid, SIGKILL);
                } else {
                    if (sigprocmask(SIG_UNBLOCK, &mask, NULL) < 0) {
                        unix_error("sigprocmask error");
                    }
                    waitfg(pid); // wait for foreground to terminate
                }
            } else { // Background job
            if (!addjob(jobs, pid, BG, cmdline)) {
                // Don't call unix_error here - just print error and continue
                printf("Failed to add background job\n");
            } else {
                // Unblock SIGCHILD signal after adding job
                if (sigprocmask(SIG_UNBLOCK, &mask, NULL) < 0) { // Use SIG_UNBLOCK, not 2
                    unix_error("sigprocmask error");
                }
                // Print information of background process - use job info, not pid2jid
                struct job_t *job = getjobpid(jobs, pid);
                if (job) {
                    printf("[%d] (%d) %s", job->jid, pid, cmdline); 
                    }
                }
            }
        }
    }
}

/* 
 * parseline - Parse the command line and build the argv array.
 * 
 * Characters enclosed in single quotes are treated as a single
 * argument.  Return true if the user has requested a BG job, false if
 * the user has requested a FG job.  
 */
int parseline(const char *cmdline, char **argv) 
{
    static char array[MAXLINE]; /* holds local copy of command line */
    char *buf = array;          /* ptr that traverses command line */
    char *delim;                /* points to first space delimiter */
    int argc;                   /* number of args */
    int bg;                     /* background job? */

    strcpy(buf, cmdline);
    buf[strlen(buf)-1] = ' ';  /* replace trailing '\n' with space */
    while (*buf && (*buf == ' ')) /* ignore leading spaces */
	buf++;

    /* Build the argv list */
    argc = 0;
    if (*buf == '\'') {
	buf++;
	delim = strchr(buf, '\'');
    }
    else {
	delim = strchr(buf, ' ');
    }

    while (delim) {
	argv[argc++] = buf;
	*delim = '\0';
	buf = delim + 1;
	while (*buf && (*buf == ' ')) /* ignore spaces */
	       buf++;

	if (*buf == '\'') {
	    buf++;
	    delim = strchr(buf, '\'');
	}
	else {
	    delim = strchr(buf, ' ');
	}
    }
    argv[argc] = NULL;
    
    if (argc == 0)  /* ignore blank line */
	return 1;

    /* should the job run in the background? */
    if ((bg = (*argv[argc-1] == '&')) != 0) {
	argv[--argc] = NULL;
    }
    return bg;
}

/* 
 * builtin_cmd - Checks if the command is a built-in shell command
 *   and executes it immediately if it is
 * 
 * Built-in commands:
 * - quit: Exit the shell
 * - jobs: List all background jobs
 * - bg <job>: Resume a stopped background job
 * - fg <job>: Bring a background job to the foreground
 *
 * Returns 1 if the command is built-in, 0 otherwise
 */
int builtin_cmd(char **argv) 
{
    if (!strcmp(argv[0], "quit")) {
        exit(0);
    }
    else if (!strcmp("&", argv[0])) {
        return 1;
    }
    else if (!strcmp("jobs", argv[0])) {
        listjobs(jobs);
        return 1;
    }
    else if (!strcmp("bg", argv[0]) || !(strcmp("fg",argv[0]))) {
        do_bgfg(argv);
        return 1;
    }

    return 0;     /* not a builtin command */
}

/* 
 * do_bgfg - Execute the built-in bg and fg commands
 *
 * The bg command resumes a stopped background job by sending it a SIGCONT signal
 * and keeps it running in the background.
 *
 * The fg command brings a background job to the foreground by sending it a SIGCONT
 * signal and waiting for it to complete.
 *
 * Job argument can be specified as:
 * - %n: Job ID
 * - n: Process ID
 *
 * Error handling includes:
 * - Missing job argument
 * - Invalid job/process ID format
 * - Non-existent job/process
 */
void do_bgfg(char **argv) 
{
    struct job_t *job; 
    int jid;
    pid_t pid;

    // Check whether it has second argument 
    if (argv[1] == NULL) {
        printf("%s command requires PID or %%jobid argument\n", argv[0]);
        return;
    }
  
    // If second argument is a job ID (starts with %)
    if (argv[1][0] == '%') {
        jid = atoi(&argv[1][1]); // Convert str to int
        job = getjobjid(jobs, jid); // Use getjobjid for JID lookup
        if (job != NULL) {
            pid = job->pid; // Get the pid
        }
        else { // If no such job 
            printf("%s: No such job\n", argv[1]);
            return;
        }
    }
    // If second argument is a process ID (numeric)
    else if (atoi(argv[1]) != 0) {
        pid = atoi(argv[1]); // Convert str to int
        job = getjobpid(jobs, pid); // Use getjobpid for PID lookup
        if(job == NULL) {  
            printf("(%d): No such process\n", pid);  
            return;  
        }      
    }
    // If argument is invalid (not numeric and doesn't start with %)
    else { 
        printf("%s: argument must be a PID or %%jobid\n", argv[0]);  
        return;  
    }

    // Send SIGCONT signal to process group
    if (kill(-pid, SIGCONT) < 0) {
        unix_error("kill error");
    }

    // Handle bg command - resume job in background
    if (!strcmp("bg", argv[0])) {
        printf("[%d] (%d) %s", job->jid, job->pid, job->cmdline);
        job->state = BG; // Set job state to background
    }
    // Handle fg command - bring job to foreground
    else if (!strcmp("fg", argv[0])) {
        job->state = FG; // Set job state to foreground
        waitfg(job->pid); // Wait for foreground job to terminate 
    }
}

/* 
 * waitfg - Block until process pid is no longer the foreground process
 *
 * Uses a busy loop around sleep() to periodically check if the process
 * is still in the foreground. This approach is simple and avoids race conditions
 * that can occur when using waitpid() in both waitfg and the signal handler.
 *
 * Note: The sleep() call allows other processes to run and reduces CPU usage
 * compared to a tight busy loop.
 */
void waitfg(pid_t pid) {
    sigset_t mask, prev_mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, &prev_mask); // Block SIGCHLD
    while (fgpid(jobs) == pid) { // Check if pid is still foreground
        sigsuspend(&prev_mask); // Wait for signal
    }
    sigprocmask(SIG_SETMASK, &prev_mask, NULL); // Restore signals
}

/*****************
 * Signal handlers
 *****************/

/* 
 * sigchld_handler - Catches SIGCHLD signals sent when a child process changes state
 *
 * This handler reaps zombie children using waitpid with WNOHANG option to avoid
 * blocking. It handles three cases:
 * 1. Normal termination (WIFEXITED): Silently delete the job
 * 2. Termination by signal (WIFSIGNALED): Print a message and delete the job
 * 3. Stopped by signal (WIFSTOPPED): Update job state and print a message
 *
 * Uses WUNTRACED to detect stopped children in addition to terminated ones.
 */
void sigchld_handler(int sig) 
{
    pid_t pid;
    int status;
    struct job_t *job;

    // Reap all available zombie children
    // WNOHANG: Return immediately if no child has exited
    // WUNTRACED: Also return if a child has stopped
    while ((pid = waitpid(-1, &status, WUNTRACED|WNOHANG)) > 0) { 
        job = getjobpid(jobs, pid);
        if (!job) continue; // Safety check

        // Check whether child terminated normally
        if (WIFEXITED(status)) {
            deletejob(jobs, pid); // Delete the job silently
        }
        // Check whether child process was stopped (ctrl-z)
        else if (WIFSTOPPED(status)) { 
            job->state = ST; // Set job state to stopped
            printf("Job [%d] (%d) stopped by signal %d\n", 
                   job->jid, pid, WSTOPSIG(status));
        }
        // Check whether child terminated due to uncaught signal (ctrl-c)
        else if (WIFSIGNALED(status)) { 
            printf("Job [%d] (%d) terminated by signal %d\n", 
                   job->jid, pid, WTERMSIG(status));
            deletejob(jobs, pid); // Delete the job after reporting
        }
    } 
    
    // Check for waitpid error (other than no more children)
    if (pid < 0 && errno != ECHILD) {
        unix_error("waitpid error");
    }
    
    return;
}

/* 
 * sigint_handler - Catches SIGINT (ctrl-c) signals
 *
 * Forwards the SIGINT signal to the entire foreground job group.
 * Using negative PID with kill() sends the signal to all processes
 * in the process group, not just the parent process.
 *
 * If there is no foreground job, the signal has no effect.
 */
void sigint_handler(int sig) 
{
    pid_t pid = fgpid(jobs);

    // Check whether pid is valid
    if (pid != 0) {
        // Send signal to entire process group of foreground job
        if (kill(-pid, sig) < 0) {
            unix_error("kill error");
        }
    }
    return;
}

/*
 * sigtstp_handler - Catches SIGTSTP (ctrl-z) signals
 *
 * Forwards the SIGTSTP signal to the entire foreground job group,
 * which suspends the processes. The job state will be updated to
 * ST (stopped) in the sigchld_handler when the stop is detected.
 *
 * If there is no foreground job, the signal has no effect.
 */
void sigtstp_handler(int sig) 
{
    pid_t pid = fgpid(jobs);
 
    // Check whether pid is valid
    if (pid != 0) {
        // Send signal to entire process group of foreground job
        if (kill(-pid, sig) < 0) {
            unix_error("kill error");
        }
    } 
    return;
}

/*********************
 * End signal handlers
 *********************/

/***********************************************
 * Helper routines that manipulate the job list
 **********************************************/

/* clearjob - Clear the entries in a job struct */
void clearjob(struct job_t *job) {
    job->pid = 0;
    job->jid = 0;
    job->state = UNDEF;
    job->cmdline[0] = '\0';
}

/* initjobs - Initialize the job list */
void initjobs(struct job_t *jobs) {
    int i;

    for (i = 0; i < MAXJOBS; i++)
	clearjob(&jobs[i]);
}

/* maxjid - Returns largest allocated job ID */
int maxjid(struct job_t *jobs) 
{
    int i, max=0;

    for (i = 0; i < MAXJOBS; i++)
	if (jobs[i].jid > max)
	    max = jobs[i].jid;
    return max;
}

/* addjob - Add a job to the job list */
int addjob(struct job_t *jobs, pid_t pid, int state, char *cmdline) 
{
    int i;
    
    if (pid < 1)
	return 0;

    for (i = 0; i < MAXJOBS; i++) {
	if (jobs[i].pid == 0) {
	    jobs[i].pid = pid;
	    jobs[i].state = state;
	    jobs[i].jid = nextjid++;
	    if (nextjid > MAXJOBS)
		nextjid = 1;
	    strcpy(jobs[i].cmdline, cmdline);
  	    if(verbose){
	        printf("Added job [%d] %d %s\n", jobs[i].jid, jobs[i].pid, jobs[i].cmdline);
            }
            return 1;
	}
    }
    printf("Tried to create too many jobs\n");
    return 0;
}

/* deletejob - Delete a job whose PID=pid from the job list */
int deletejob(struct job_t *jobs, pid_t pid) 
{
    int i;

    if (pid < 1)
	return 0;

    for (i = 0; i < MAXJOBS; i++) {
	if (jobs[i].pid == pid) {
	    clearjob(&jobs[i]);
	    nextjid = maxjid(jobs)+1;
	    return 1;
	}
    }
    return 0;
}

/* fgpid - Return PID of current foreground job, 0 if no such job */
pid_t fgpid(struct job_t *jobs) {
    int i;

    for (i = 0; i < MAXJOBS; i++)
	if (jobs[i].state == FG)
	    return jobs[i].pid;
    return 0;
}

/* getjobpid  - Find a job (by PID) on the job list */
struct job_t *getjobpid(struct job_t *jobs, pid_t pid) {
    int i;

    if (pid < 1)
	return NULL;
    for (i = 0; i < MAXJOBS; i++)
	if (jobs[i].pid == pid)
	    return &jobs[i];
    return NULL;
}

/* getjobjid  - Find a job (by JID) on the job list */
struct job_t *getjobjid(struct job_t *jobs, int jid) 
{
    int i;

    if (jid < 1)
	return NULL;
    for (i = 0; i < MAXJOBS; i++)
	if (jobs[i].jid == jid)
	    return &jobs[i];
    return NULL;
}

/* pid2jid - Map process ID to job ID */
int pid2jid(pid_t pid) 
{
    int i;

    if (pid < 1)
	return 0;
    for (i = 0; i < MAXJOBS; i++)
	if (jobs[i].pid == pid) {
            return jobs[i].jid;
        }
    return 0;
}

/* listjobs - Print the job list */
void listjobs(struct job_t *jobs) 
{
    int i;
    
    for (i = 0; i < MAXJOBS; i++) {
	if (jobs[i].pid != 0 && jobs[i].state != FG) {
            printf("[%d] (%d) ", jobs[i].jid, jobs[i].pid);
	    switch (jobs[i].state) {
		case BG: 
		    printf("Running ");
		    break;
		case ST: 
		    printf("Stopped ");
		    break;
	    default:
		    printf("listjobs: Internal error: job[%d].state=%d ", 
			   i, jobs[i].state);
	    }
	    printf("%s", jobs[i].cmdline);
	}
    }
}
/******************************
 * end job list helper routines
 ******************************/


/***********************
 * Other helper routines
 ***********************/

/*
 * usage - print a help message
 */
void usage(void) 
{
    printf("Usage: shell [-hvp]\n");
    printf("   -h   print this message\n");
    printf("   -v   print additional diagnostic information\n");
    printf("   -p   do not emit a command prompt\n");
    exit(1);
}

/*
 * unix_error - unix-style error routine
 */
void unix_error(char *msg)
{
    fprintf(stdout, "%s: %s\n", msg, strerror(errno));
    exit(1);
}

/*
 * app_error - application-style error routine
 */
void app_error(char *msg)
{
    fprintf(stdout, "%s\n", msg);
    exit(1);
}

/*
 * Signal - wrapper for the sigaction function
 */
handler_t *Signal(int signum, handler_t *handler) 
{
    struct sigaction action, old_action;

    action.sa_handler = handler;  
    sigemptyset(&action.sa_mask); /* block sigs of type being handled */
    action.sa_flags = SA_RESTART; /* restart syscalls if possible */

    if (sigaction(signum, &action, &old_action) < 0)
	unix_error("Signal error");
    return (old_action.sa_handler);
}

/*
 * sigquit_handler - The driver program can gracefully terminate the
 *    child shell by sending it a SIGQUIT signal.
 */
void sigquit_handler(int sig) 
{
    printf("Terminating after receipt of SIGQUIT signal\n");
    exit(1);
}