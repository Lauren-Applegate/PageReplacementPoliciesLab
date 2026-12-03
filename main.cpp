#include <iostream>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/errno.h>
#include <linux/ptrace.h>
#include <sys/user.h>
#include <string>  
#include <cstdlib>
#include <deque>
#include <list>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

typedef unsigned long long ull;

//FIFO: evict the page that has been there the longest
static std::deque<ull> fifo_queue;
static std::unordered_set<ull> fifo_set;

bool fifo_policy(ull page, size_t cap) {
    if (fifo_set.count(page)) return false;          //FIFO ignores hits
    if (fifo_queue.size() >= cap) {                  //evict the oldest
        fifo_set.erase(fifo_queue.front());
        fifo_queue.pop_front();
    }
    fifo_queue.push_back(page);
    fifo_set.insert(page);
    return true;                                     // fault
}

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

    bool (*access_page)(ull, size_t) = fifo_policy;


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
        
        unsigned long mref = 0;                   
        unsigned long faults = 0;                   
        ull last_page = ~0ULL;
      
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
            ull mem_addr = regs.rip;
            ull page_num = mem_addr / page_size;

            mref++;
            bool new_page = (page_num != last_page);
            bool fault = access_page(page_num, num_pages);
            if (fault) faults++;

            if (quiet) {
    		if (fault) {
        	    std::printf("Page Fault #%lu at %llx\n", faults, page_num); 
		}
	    } else if (new_page) {
    		std::printf("[%lu/%lu] At: %llx  Page: %llx\n", mref, faults, mem_addr, page_num);
	    } else if (verbose) {
                std::printf("[%lu/%lu] At: %llx\n", mref, faults, mem_addr);
            }
            last_page = page_num;

	    if (errno)
                perror("After GET_SYSCALL_INFO");
         
            // PTRACE_SINGLESTEP replaced PTRACE_SYSCALL
            ptrace((__ptrace_request) PTRACE_SINGLESTEP, ch_pid, nullptr, nullptr);
        }
        double pct = mref ? 100.0 * faults / mref : 0.0;
        std::printf("Page Allocation: %d, RefCount: %lu, Page Faults: %lu (%.4f%%)\n", num_pages, mref, faults, pct);
    }
    return 0;
}

