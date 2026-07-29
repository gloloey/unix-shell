# unix-shell

A Unix shell written from scratch in C, supporting job control,
foreground/background execution, pipelines, and signal-driven process
management — no shell libraries, just `fork`/`execve`/`waitpid` and
POSIX signal handling.

## What it does

- Parses and executes command lines, including background jobs (`cmd &`)
- Maintains a job list (running / stopped / background / foreground)
  with `jobs`, `bg`, and `fg` builtins
- Installs custom handlers for `SIGCHLD`, `SIGINT`, and `SIGTSTP` so that
  Ctrl-C and Ctrl-Z are forwarded to the correct foreground process
  **group** (not the shell itself), and reaps terminated/stopped
  children without races between the handler and the main loop
- Uses `sigprocmask` to block `SIGCHLD` around job-list mutation,
  avoiding a classic race between a child's async death and the parent
  adding it to the job list

The core logic is in [`tsh.c`](tsh.c) — `eval()`, `do_bgfg()`,
`waitfg()`, and the three signal handlers.

## Verifying it

```
make
./sdriver.pl -t traces/trace01.txt -s ./tsh -a "-p"
```

`sdriver.pl` and the `traces/` directory drive the shell through 16
scenarios (basic exec, background jobs, Ctrl-C/Ctrl-Z forwarding,
`fg`/`bg`, signal races, nonexistent commands, etc.) and diff the
output against a reference shell's behavior. `myspin.c`, `mysplit.c`,
`mystop.c`, and `myint.c` are small helper programs the traces use to
generate predictable signals — they, `sdriver.pl`, and the trace files
are course-provided test infrastructure, not my own implementation;
`tsh.c` is the shell itself.

## Background

Built for a Yeshiva University Operating Systems course (based on the
CS:APP Shell Lab), published with instructor permission.
