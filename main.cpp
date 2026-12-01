#include <iostream>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/errno.h>
#include <linux/ptrace.h>
#include <sys/user.h> // needed for user_regs_struct

int main(int argc, char* argv[]) {
    pid_t ch_pid = fork();
    if (ch_pid == 0) {
        // Tell parent to trace this process
        ptrace(static_cast<__ptrace_request>(PTRACE_TRACEME), getpid(), nullptr, nullptr);
        raise(SIGSTOP); // stop myself so the parent can start tracing
        char *args[] = {(char *) "./short-loop", nullptr};
        execvp(args[0], args);
    } else {
        // Wait for the child to stop before starting to trace it
        wait(nullptr);
        perror("After first wait in parent");
        ptrace((__ptrace_request) PTRACE_SETOPTIONS, ch_pid, nullptr, PTRACE_O_TRACESYSGOOD);
        perror("After PTRACE_SETOPTIONS");
        // PTRACE_SYSCALL replaced with PTRACE_SINGLESTEP so the child stops after every instruction
        ptrace((__ptrace_request) PTRACE_SINGLESTEP, ch_pid, nullptr, nullptr);
        perror("After PTRACE_SYSCALL");
        // Get the system page size once before the loop
        long page_size = sysconf(_SC_PAGESIZE);
        while(true) {
            int status;
            pid_t who = wait(&status);
            // Stop the loop when the child has exited so the final instruction isn't printed twice
            if (WIFEXITED(status)) break;
            if (errno)
                perror("After parent wait in loop");
            if (who == -1 || errno) break;
            // PTRACE_GETREGS replaced PTRACE_GET_SYSCALL_INFO
            user_regs_struct regs;
            ptrace((__ptrace_request) PTRACE_GETREGS, ch_pid, nullptr, &regs);
            unsigned long long mem_addr = regs.rip;
            unsigned long long page_num = mem_addr / page_size;
            // Print the address and page number in hex
            std::printf("At: %llx  Page: %llx\n", mem_addr, page_num);
	    if (errno)
                perror("After GET_SYSCALL_INFO");
         
            // PTRACE_SINGLESTEP replaced PTRACE_SYSCALL
            ptrace((__ptrace_request) PTRACE_SINGLESTEP, ch_pid, nullptr, nullptr);
        }
        std::cout << "From Parent" << std::endl;
    }
    return 0;
}

