#include <iostream>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/errno.h>
#include <linux/ptrace.h>
#include <sys/user.h> // needed for user_regs_struct
#include <string>  
#include <cstdlib>  // for atoi

int main(int argc, char* argv[]) {
    
    std::string policy = "fifo";
    int num_pages = 10;
    bool verbose = false;
    bool quiet = false;
    int i = 1;   // the first argument would be ./vmtrace, so skip that
    // stay within bounds and stop before the traced program
    while (i < argc && argv[i][0] == '-') {
        std::string arg = argv[i];
        if (arg == "-p") {
            i++;      // allows the next loop to pass the policy name
            if (i >= argc || argv[i][0] == '-') {
                std::cerr << "Missing value for -p\n";
                return 1;
            }
            policy = argv[i];
             
         } else if (arg == "-n") {
            i++;
            if (i >= argc || argv[i][0] == '-') {
               std::cerr << "Missing value for -n\n";
               return 1;
            }
            num_pages = atoi(argv[i]);
         } else if (arg == "-v") {
            verbose = true;
         } else if (arg == "-q") {
            quiet = true;
         } else {
            std::cerr << "Unknown option" << arg << "\n";
            return 1;
         }
         i++;
    }
    // If there are no more arguments, then no program name was provided
    if (i >= argc) {
       std::cerr << "No program name was provided\n";
       return 1;
    }


    pid_t ch_pid = fork();
    if (ch_pid == 0) {
        // Tell parent to trace this process
        ptrace(static_cast<__ptrace_request>(PTRACE_TRACEME), getpid(), nullptr, nullptr);
        raise(SIGSTOP); // stop myself so the parent can start tracing
        execvp(argv[i], &argv[i]);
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

