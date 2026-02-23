#include "syscall.h"
#include "string.h"
#include "shell.h"

#define BUFSIZE 1024
#define MAXARGS 8

typedef struct command {
	char* argv[MAXARGS];
	int argc;
	char* infile;
	char* outfile;
	int use_pipe;
	char* pipe_cmd;
} command_t;

command_t command;

// helper function for parser
char* find_terminator(char* buf) {
	char* p = buf;
	while(*p) {
		switch(*p) {
			case ' ':
			case '\0':
			case FIN:
			case FOUT:
			case PIPE:
				return p;
			default:
				p++;
				break;
		}
	}
	return p;
}

int parse(char* buf, char** argv) {
	// FIXME
	// feel free to change this function however you see fit
	
	int argc = 0;
	char temp;
	char *head, *end;
	head = buf;

	memset(&command, 0, sizeof(command_t));

	for(;;) { // find each argv
		while(*head == ' ') head++;
		argv[argc++] = head;
		end = find_terminator(head);

		// inner loop handles all file redirection
		// it may be redirected multiple times
		for(;;) {
			temp = *end;
			*end = '\0';
			switch(temp) {
				case ' ':
					while(*(++head) == ' ') ;
					continue;

				case '\0':
					return argc;

				case FOUT:
					// FIXME
					while(*end == ' ') end++;
					command.outfile = end;
					while(*end && *end != ' ') end++;
					temp = *end;
					*end = '\0';
					head = end + 1;
					continue;
					
				case FIN:
					// FIXME
					while(*end == ' ') end++;
					command.infile = end;
					while(*end && *end != ' ') end++;
					temp = *end;
					*end = '\0'; // cut off the buffer
					head = end + 1;
					continue;

				case PIPE:
					// FIXME
					command.use_pipe = 1;
					*end = '\0';
					command.pipe_cmd = end + 1;
					return argc;

				default:
					*head = temp;
					break;
			}
			break;
		}

	}
}

int main()
{
    char buf[BUFSIZE]; 

  	_open(CONSOLEOUT, "dev/uart1");		// console device
	_close(STDIN);              		// close any existing stdin
	_uiodup(CONSOLEOUT, STDIN);      	// stdin from console
	_close(STDOUT);              		// close any existing stdout
	_uiodup(CONSOLEOUT, STDOUT);     	// stdout to console

	printf("Starting 391 Shell\n");

	for (;;)
	{
		printf("LUMON OS> ");
		getsn(buf, BUFSIZE - 1);

		if (0 == strcmp(buf, "exit"))
		_exit();

		// FIXME
		// Call your parse function and exec the user input
		command_t cmds[8]; // hardcode it to 8 for now
		int cmd_count = 0;
		// parse the first command
		char* p = buf;
		cmds[cmd_count].argc = parse(p, cmds[cmd_count].argv);
		cmds[cmd_count].infile = command.infile;
		cmds[cmd_count].outfile = command.outfile;
		cmds[cmd_count].use_pipe = command.use_pipe;
		cmds[cmd_count].pipe_cmd = command.pipe_cmd;
		cmd_count++;

		//parse all commands and store it into cmds
		while(cmds[cmd_count - 1].use_pipe == 1) {
			p = cmds[cmd_count - 1].pipe_cmd;
			cmds[cmd_count].argc = parse(p, cmds[cmd_count].argv);
			cmds[cmd_count].infile = command.infile;
			cmds[cmd_count].outfile = command.outfile;
			cmds[cmd_count].use_pipe = command.use_pipe;
			cmds[cmd_count].pipe_cmd = command.pipe_cmd;
			cmd_count++;
		}

		if(cmd_count == 1 && cmds[0].use_pipe == 0) {
			int tid = _fork();
			if(tid == 0) {
				// child
				if(cmds[0].infile) {
					_close(0);
					_open(0, cmds[0].infile);
				}

				if(cmds[0].outfile) {
					_close(1);
					_fscreate(cmds[0].outfile);
					_open(1, cmds[0].outfile);
				}

				// Open the executable file and pass fd to _exec
				int exec_fd = _open(-1, cmds[0].argv[0]);
				if(exec_fd < 0) {
					_exit();
				}
				_exec(exec_fd, cmds[0].argc, cmds[0].argv);
				_exit();
			}
			_wait(tid);
		}

		else {// Pipeline cmd1| cmd2 | cmd3 ...
			int pipes[cmd_count - 1][2]; // create a 2d array for pipe file descriptors

			// create n-1 pipes
			for(int i = 0; i < cmd_count - 1; i++) {
				_pipe(&pipes[i][1], &pipes[i][0]);
			}

			for(int i = 0; i < cmd_count; i++) {
				int tid = _fork();
				if(tid == 0) {
					if(i == 0) {
						_close(1);
						_uiodup(pipes[0][1], 1);
					}

					else if(i == cmd_count - 1) {
						_close(0);
						_uiodup(pipes[i - 1][0], 0);
					}

					else {
						_close(0);
						_uiodup(pipes[i-1][0], 0);
						_close(1);
						_uiodup(pipes[i][1], 1);
					}

					// redirection will still apply to all commands
					if(cmds[i].infile) {
						_close(0);
						_open(0, cmds[i].infile);
					}

					if(cmds[i].outfile) {
						_close(1);
						_fscreate(cmds[i].outfile);
						_open(1, cmds[i].outfile);
					}

					// Open the executable file and pass fd to _exec
					int exec_fd = _open(-1, cmds[i].argv[0]);
					if(exec_fd < 0) {
						_exit();
					}
					_exec(exec_fd, cmds[i].argc, cmds[i].argv);
					_exit();
				}
			}

			// parent closes all pipes
			for(int i = 0; i < cmd_count - 1; i++) {
				_close(pipes[i][0]);
				_close(pipes[i][1]);
			}

			// parent waits for all children to exit
			for(int i = 0; i < cmd_count; i++) {
				_wait(-1);
			}
		}
	}
}