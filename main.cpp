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
static std::deque<ull> fifo_queue;           // front of the queue is oldest and back is newest
static std::unordered_set<ull> fifo_set;     // set of all pages

bool fifo_policy(ull page, size_t cap) {
    // count returns 1 if the page is in the set and 0 if it is not found
    if (fifo_set.count(page)) return false;          //FIFO ignores hits nothing todo
    if (fifo_queue.size() >= cap) {                  //memory is full so evict the oldest
        fifo_set.erase(fifo_queue.front());          // remove from the set first then the queue
        fifo_queue.pop_front();
    }
    fifo_queue.push_back(page);                      // load the new page as the newest
    fifo_set.insert(page);                           // record in set
    return true;                                     // fault
}

//LRU: evict the page that has been used the longest ago
static std::list<ull> lru_list;			// list with the front as most recently used and back as least recently used
static std::unordered_map<ull, std::list<ull>::iterator> lru_map;         // Maps each page to its node in lru_list

bool lru_policy(ull page, size_t cap) {
    // Look up the page. Will hold lru_map.end() if not found
    // auto will figure the type out
    auto it = lru_map.find(page);   

    if (it != lru_map.end()) {                       // hit, page was found in map
        lru_list.splice(lru_list.begin(), lru_list, it->second);         // update the list to move the page to front
        return false;
    }
    if (lru_list.size() >= cap) {                    // if the list is full, then remove the back
        lru_map.erase(lru_list.back());              // remove from map first
        lru_list.pop_back();			     // then from list
    }
    lru_list.push_front(page);                      // add the page to the front for most recently used
    lru_map[page] = lru_list.begin();               // record it's node in the map
    return true;				    // miss is a page fault
}

//Second Chance/Clock: implements fifo but you have a second chance if hit
static std::vector<ull> clk_pages;                  // ring of frames
static std::vector<bool> clk_ref;		    // holds the frames and associated bit
static std::unordered_map<ull, size_t> clk_index;   // maps page number to it's frame number
static size_t clk_hand = 0;                         // frame the clock is currently at

bool clock_policy(ull page, size_t cap) {
    // look up the page in index, will hold clk_index(end) if not found
    // auto will figure out the type
    auto it = clk_index.find(page);

    if (it != clk_index.end()) {                    // hit, the page was found 
        clk_ref[it->second] = true;		    // set the bit 
        return false;
    }

    if (clk_pages.size() < cap) {                   // If not present and room available to add
        clk_index[page] = clk_pages.size();         // map page to frame
        clk_pages.push_back(page);                  // add to the back
        clk_ref.push_back(true);                    // set the bit
        return true;
    }

    while (clk_ref[clk_hand]) {                      // find which entry to take out
        clk_ref[clk_hand] = false;                   // If 1, then set the bit to 0
        clk_hand = (clk_hand + 1) % cap;             // go to next entry, wrapping if at the end
    }

    clk_index.erase(clk_pages[clk_hand]);            // take out the entry 
    clk_pages[clk_hand] = page;                      // place the new page
    clk_ref[clk_hand] = true;                        // set the bit and the reference
    clk_index[page] = clk_hand;
    clk_hand = (clk_hand + 1) % cap;                 // advance the hand, wrapping if at the end
    return true;
}


//LFU: evict the least used entry
struct LfuEntry { unsigned long count; ull loaded; };	// represents how many times it has been hit  and a count when there's a tie
static std::unordered_map<ull, LfuEntry> lfu_pages;     // map each page to an entry
static ull lfu_loads = 0;				// counter increases every time a page is loaded

bool lfu_policy(ull page, size_t cap) {
    // finds the page, and holds lfu_pages(end) if not found
    // auto will figure out the type
    auto it = lfu_pages.find(page);

    if (it != lfu_pages.end()) {        	// hit since page was found 
        it->second.count++;			// add to the count
        return false;
    }

    if (lfu_pages.size() >= cap) { 	        // a miss with memory full, need to chose who to evict
	auto victim = lfu_pages.begin();        // start with assuming first page
	// scans every page to find the lowest count to evict
        for (auto p = lfu_pages.begin(); p != lfu_pages.end(); ++p) {
            if (p->second.count < victim->second.count ||
                (p->second.count == victim->second.count &&    // tie breaker
                 p->second.loaded < victim->second.loaded))
                victim = p;
        }
	lfu_pages.erase(victim);		// remove the victim
     }

     lfu_pages[page] = {1, lfu_loads++};	// loads the new page with one count and increments the total load
     return true;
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
    if (policy == "lru") {
        access_page = lru_policy;
    } else if (policy == "clock") {
        access_page = clock_policy;
    } else if (policy == "lfu") {
	access_page = lfu_policy;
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

