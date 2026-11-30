#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>

struct Child { pid_t pid; int control, pcm; };

static int moved(int fd) {
    int result=fcntl(fd,F_DUPFD,10);
    assert(result>=10);
    assert(close(fd)==0);
    return result;
}

static Child start_worker(const char* worker, int external_output=-1) {
    int control[2], audio[2];
    assert(pipe(control)==0 && pipe(audio)==0);
    for (int i=0;i<2;++i) { control[i]=moved(control[i]); audio[i]=moved(audio[i]); }
    if (external_output>=0) {
        close(audio[1]);
        audio[1]=fcntl(external_output,F_DUPFD,10);
        assert(audio[1]>=10);
    }
    pid_t pid=fork();
    assert(pid>=0);
    if (!pid) {
        assert(dup2(control[0],0)==0 && dup2(audio[1],3)==3);
        for (int i=0;i<2;++i) { close(control[i]); close(audio[i]); }
        if (external_output>=0) close(external_output);
        execl(worker,worker,(char*)0);
        _exit(127);
    }
    close(control[0]);close(audio[1]);
    Child child={pid,control[1],audio[0]};
    return child;
}

static int wait_child(pid_t pid) {
    int status=0;
    for (int i=0;i<300;++i) {
        pid_t n=waitpid(pid,&status,WNOHANG);
        if (n==pid) return status;
        assert(n==0);
        usleep(10000);
    }
    kill(pid,SIGKILL);
    waitpid(pid,&status,0);
    assert(!"microphone worker did not terminate");
    return status;
}

static bool readable(int fd) {
    fd_set fds; FD_ZERO(&fds); FD_SET(fd,&fds);
    struct timeval limit={3,0};
    int rc;
    do { rc=select(fd+1,&fds,0,0,&limit); } while (rc<0 && errno==EINTR);
    return rc==1;
}
static void begin(Child& child) { assert(write(child.control,"S",1)==1); }
static void end(Child& child, bool success=true) {
    close(child.control);
    int status=wait_child(child.pid);
    close(child.pcm);
    assert(WIFEXITED(status) && (WEXITSTATUS(status)==0)==success);
}
static void end_blocked(Child& child) {
    close(child.control);
    int status=wait_child(child.pid);
    close(child.pcm);
    assert(WIFSIGNALED(status) && WTERMSIG(status)==SIGALRM);
}
static bool marker_exists(const char* path) {
    for (int i=0;i<300;++i) { if (access(path,F_OK)==0) return true; usleep(10000); }
    return false;
}

int main(int argc, char** argv) {
    assert(argc==4);
    const char* worker=argv[1];
    assert(setenv("NBT_MIC_TEST_LIBRARY",argv[2],1)==0);
    assert(setenv("TEST_MIC_MARKER",argv[3],1)==0);
    const std::string closed=std::string(argv[3])+".closed";
    const std::string stopped=std::string(argv[3])+".stopped";
    const std::string blocked_marker=std::string(argv[3])+".blocked";
    assert(setenv("TEST_MIC_CLOSED",closed.c_str(),1)==0);
    assert(setenv("TEST_MIC_STOPPED",stopped.c_str(),1)==0);
    assert(setenv("TEST_MIC_BLOCKED",blocked_marker.c_str(),1)==0);
    unlink(closed.c_str());
    unlink(stopped.c_str());
    unlink(blocked_marker.c_str());
    unlink(argv[3]);
    Child idle=start_worker(worker);
    usleep(100000);
    assert(access(argv[3],F_OK)!=0);
    end(idle,false);
    assert(access(argv[3],F_OK)!=0);

    assert(setenv("TEST_MIC_MODE","fallback",1)==0);
    Child active=start_worker(worker);
    begin(active);
    assert(readable(active.pcm));
    int16_t pcm[256];
    assert(read(active.pcm,pcm,sizeof(pcm))==(ssize_t)sizeof(pcm));
    assert(marker_exists(argv[3]));
    FILE* marker=fopen(argv[3],"r");
    char name[80]={0};
    assert(marker && fgets(name,sizeof(name),marker) && fclose(marker)==0);
    assert(strstr(name,"/output_multich_0"));
    end(active);
    assert(access(closed.c_str(),F_OK)==0);
    assert(access(stopped.c_str(),F_OK)==0);

    unlink(closed.c_str());
    unlink(stopped.c_str());
    assert(setenv("TEST_MIC_MODE","start-fail",1)==0);
    Child start_failure=start_worker(worker);
    begin(start_failure);
    assert(readable(start_failure.pcm));
    assert(read(start_failure.pcm,pcm,sizeof(pcm))==0);
    end(start_failure,false);
    assert(access(closed.c_str(),F_OK)==0);
    assert(access(stopped.c_str(),F_OK)!=0);

    for (int i=0;i<2;++i) {
        unlink(closed.c_str());
        unlink(stopped.c_str());
        assert(setenv("TEST_MIC_MODE",i==0?"stop-fail":"close-fail",1)==0);
        Child cleanup_failure=start_worker(worker);
        begin(cleanup_failure);
        assert(readable(cleanup_failure.pcm));
        assert(read(cleanup_failure.pcm,pcm,sizeof(pcm))==(ssize_t)sizeof(pcm));
        end(cleanup_failure,false);
        assert(access(stopped.c_str(),F_OK)==0 && access(closed.c_str(),F_OK)==0);
    }

    unlink(argv[3]);
    assert(setenv("TEST_MIC_MODE","open-fail",1)==0);
    Child failure=start_worker(worker);
    begin(failure);
    assert(readable(failure.pcm));
    assert(read(failure.pcm,pcm,sizeof(pcm))==0);
    end(failure,false);

    assert(setenv("TEST_MIC_MODE","blocked",1)==0);
    Child blocked=start_worker(worker);
    begin(blocked);
    assert(marker_exists(blocked_marker.c_str()));
    end_blocked(blocked);

    unlink(argv[3]);
    unlink(blocked_marker.c_str());
    unlink(closed.c_str());
    unlink(stopped.c_str());
    int output[2], ready[2];
    assert(pipe(output)==0 && pipe(ready)==0);
    pid_t supervisor=fork();
    assert(supervisor>=0);
    if (!supervisor) {
        close(output[0]);close(ready[0]);
        Child orphan=start_worker(worker,output[1]);
        close(output[1]);close(orphan.pcm);
        begin(orphan);
        assert(write(ready[1],"R",1)==1);
        close(ready[1]);
        for (;;) pause();
    }
    close(output[1]);close(ready[1]);
    char msg=0;
    assert(read(ready[0],&msg,1)==1 && msg=='R');
    close(ready[0]);
    assert(marker_exists(blocked_marker.c_str()));
    assert(kill(supervisor,SIGKILL)==0);
    int status=0;
    assert(waitpid(supervisor,&status,0)==supervisor && WIFSIGNALED(status));
    assert(readable(output[0]));
    assert(read(output[0],pcm,sizeof(pcm))==0);
    close(output[0]);
    unlink(argv[3]);
    unlink(closed.c_str());
    unlink(stopped.c_str());
    unlink(blocked_marker.c_str());
    return 0;
}
