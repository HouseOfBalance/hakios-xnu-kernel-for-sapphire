#include "init.h"
#ifdef SAPPHIRE_ADB_CONSOLE
/* The parent reads the child's output after wait. These tools emit < 1 KiB. */
void command_sapphire_tool(int argc,char **argv)
{
	int fds[2];
	if(syscall_pipe(fds)<0) {say("pipe failed\n");return;}
	char channel[16], path[64], *args[]={argv[0],channel,argc>1?argv[1]:NULL,NULL}, *env[]={NULL};
	append_number(channel,0,sizeof(channel),fds[1]);
	append(path,append(path,0,sizeof(path),"/bin/"),sizeof(path),argv[0]);
	int32_t pid=0, status=0;
	long err=syscall6(244,(long)&pid,(long)path,0,(long)args,(long)env,0);
	syscall6(SYS_close,fds[1],0,0,0,0,0);
	if(err) say_failed("spawn",path,err);
	else {
		long child=syscall6(7,pid,(long)&status,0,0,0,0);
		if(child!=pid) say("wait failed\n");
		else {
			char buf[1024];
			long n;
			while((n=syscall6(SYS_read,fds[0],(long)buf,sizeof(buf),0,0,0))>0)
				syscall6(SYS_write,console,(long)buf,n,0,0,0);
			if(status) {say("wait status ");say_number(status);say("\n");}
		}
	}
	syscall6(SYS_close,fds[0],0,0,0,0,0);
}
#endif
