#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
static unsigned long ksym(const char*want){
 FILE*f=fopen("/proc/kallsyms","r"); if(!f) return 0;
 char ln[256],name[128],type; unsigned long a;
 while(fgets(ln,sizeof ln,f)){
   if(sscanf(ln,"%lx %c %127s",&a,&type,name)==3 && !strcmp(name,want)){fclose(f);return a;}
 }
 fclose(f); return 0;
}
int main(void){
 mkdir("/proc",0755);mkdir("/dev",0755);
 mount("proc","/proc","proc",0,NULL); mount("devtmpfs","/dev","devtmpfs",0,NULL);
 unsigned long text=ksym("_text"), itask=ksym("init_task"), ashm=ksym("ashmem_mutex");
 unsigned long ims=ksym("ip_mc_source"), imj=ksym("ip_mc_join_group"), sso=ksym("__arm64_sys_setsockopt"), cfi=ksym("_copy_from_user");
 int fd=open("/dev/console",O_WRONLY);
 char b[256]; int n=snprintf(b,sizeof b,"[init] _text=%lx init_task=%lx ashm=%lx ip_mc_source=%lx ip_mc_join_group=%lx setsockopt=%lx copy_from_user=%lx\n",text,itask,ashm,ims,imj,sso,cfi);
 if(fd>=0)write(fd,b,n);
 if(!itask){ if(fd>=0)write(fd,"[init] no init_task\n",20); return 1; }
 unsigned long fake=itask+0x6D0;   /* guest: pi_waiters 偏移 0x6D0，其后 pi_top_task 亦为 0 */
 snprintf(b,sizeof b,"[init] fake_lock=%lx\n",fake); if(fd>=0)write(fd,b,strlen(b));
 snprintf(b,sizeof b,"0x%lx",text);              setenv("G12_TEXT_BASE",b,1);
 snprintf(b,sizeof b,"0x%lx",fake);              setenv("G12_FLOCK",b,1);
 setenv("G12_FL_IN_STAMP","1",1);
 setenv("G12_R1ONLY","1",1);
 setenv("G12_TASK_ABS","0xffff000009142600",1);   /* guest init_task */
 setenv("G12_R1_PC","0xffff000009142be8",1);
 setenv("G12_R1_RIGHT","0",1);
 setenv("G12_R1_LEFT","0xffff000009142600",1);
 setenv("G12_T2_FOREVER","1",1);
 setenv("G12_STAMP_SM","1",1);
 /* G12_STAMP_SM_MAGIC 关闭：用真实 FLOCK 作为 lock 字段 */
 setenv("G12_FILL","0x4141414141414141",1);
 setenv("G12_HIST","1",1);
 char *av[]={"gl12g","root",NULL}; execv("/gl12g",av);
 if(fd>=0)write(fd,"[init] execv failed\n",20);
 while(1)sleep(3600);
}
