/* The actual Program loop, with a deterministic reply-file and SPS clock. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#define PXL_HOST_TEST
#ifndef PXL_CORE_SOURCE
#define PXL_CORE_SOURCE "../native/telemetry_core.c"
#endif
#ifndef PXL_DRIVER_SOURCE
#define PXL_DRIVER_SOURCE "../native/telemetry_driver.c"
#define HOST_CANDIDATE
#endif
#include PXL_CORE_SOURCE

#define MAC_A "000000000001"
#define MAC_B "000000000002"
int scenario, ms, requests, publications, confirms, last_stat_ms=-10000;
int violation, id_count, ids[128], due=-1;
int stats_count, last_publication=-1, fresh_b=0, fresh_zero=0;
float values[13];
char reply[PX_BYTES], queued[PX_BYTES], texts[3][4096];
jmp_buf done;

FILE *host_fopen(char *path, char *mode) {
    FILE *file;
    if (strcmp(path,"/user/pixlite-telemetry.json") || strcmp(mode,"r")) {
        violation=1; return NULL;
    }
    if (!reply[0]) return NULL;
    file=tmpfile();
    if (!file) return NULL;
    fputs(reply,file); rewind(file);
    return file;
}
float getinput(int index) {
    if (index==1) return 10;
    if (index!=0) return 0;
    if ((scenario==7 || scenario==18) && ms>=6000 && ms<6500) return 0;
    if (scenario==9 && ms>=5000 && ms<5500) return 0;
    if (scenario==10 && ms>=1250) return 0;
    return 1;
}
char *getinputtext(int index) {
    const char *mac=MAC_A;
    char *copy;
    if (index!=0) { violation=1; return NULL; }
    if ((scenario==1 && ms>=3000 && ms<6000) ||
        (scenario==7 && ms>=3000) ||
        (scenario==8 && ms>=750 && ms<2000)) mac=MAC_B;
    if (scenario==9 && ms<2000) mac="bad";
    copy=malloc(strlen(mac)+1);
    if (copy) strcpy(copy,mac);
    return copy;
}
unsigned int getcurrenttime() { return 1000+ms/1000; }
void setoutput(int index, float value) {
    if (index<0 || index>=13) { violation=1; return; }
    values[index]=value;
    if (index==0 && value==1) {
        publications++; last_publication=ms;
        /* No fresh flag before confirmation/data/text, even on a good sample. */
        if (confirms<publications || values[2]!=1 || !strstr(texts[1],"Temperature:")) violation=1;
        if (scenario==11) {
            if (values[1]!=0 || values[11]!=0 || values[12]!=0 ||
                !strstr(texts[2],"unsupported")) violation=1;
            else fresh_zero++;
        } else if (values[1]==31 && scenario==7 && ms>=6500) fresh_b++;
        else if (values[1]!=27 || values[11]!=1 || values[12]!=4 ||
                 !strstr(texts[2],"Overcurrent")) violation=1;
        if ((scenario==1 || scenario==7) && ms>=3000 && ms<6500) violation=1;
        if ((scenario==5 || scenario==6 || scenario==13 || scenario==14) && ms<15000) violation=1;
        if (scenario==9 && ms<5500) violation=1;
        if (scenario==18 && ms<6500) violation=1;
        if (scenario==12 && ms>=12000 && ms<25000) violation=1;
    }
}
void setoutputtext(int index, char *text) {
    int id, i, cap, confirm, ports=4, banks=1, power=1;
    const char *mac=MAC_A;
    if (index<0 || index>2 || strlen(text)>=sizeof(texts[index])) { violation=1; return; }
    strcpy(texts[index],text);
    if (index!=0) return;
    requests++;
    if (!getinput(0)) violation=1;
    if ((scenario==1 && ms>=3000) || (scenario==7 && ms>=3000 && ms<6500) ||
        (scenario==8 && ms>=750) || (scenario==9 && ms<5500) ||
        (scenario==18 && ms>=1500 && ms<6500)) violation=1;
    if (!px_parse(text)) { violation=1; return; }
    cap=px_equal(px_key(0,"req"),"constantRead");
    if (!cap && !px_equal(px_key(0,"req"),"statisticRead")) { violation=1; return; }
    id=px_integer(px_key(0,"id"),16000000);
    if (id<1 || id_count>=128) { violation=1; return; }
    for (i=0;i<id_count;i++) if (ids[i]==id) violation=1;
    ids[id_count++]=id;
    /* A closing capability request follows statistics within the five-second window. */
    confirm=cap && ms-last_stat_ms<=5000;
    if (confirm) confirms++;
    if (!cap) { stats_count++; last_stat_ms=ms; }
    queued[0]=0; due=-1;
    if (scenario==12 && ms>=3000 && ms<25000) return;
    if (scenario==5 && confirm && confirms==1) return;
    if (scenario==13 && !cap && stats_count==1) {
        /* Deliver the matching statistics after the timeout, not as fresh data. */
        sprintf(queued,"{\"resp\":\"statisticRead\",\"id\":%d,\"result\":{\"statistic\":{\"dev\":{\"temp\":{\"current\":99}}}}}",id);
        due=ms+7000; return;
    }
    if (scenario==6 && confirm && confirms==1) {
        /* A previous ID, then no current matching confirmation. */
        id--;
    }
    if (scenario==7 && ms>=3000) mac=MAC_B;
    if (confirm && (scenario==2 || (scenario==18 && confirms==1))) mac=MAC_B;
    if (confirm && scenario==3) ports=5;
    if (confirm && scenario==16) banks=2;
    if (confirm && scenario==17) power=0;
    if (scenario==11) { ports=16; banks=0; power=0; }
    if (confirm && scenario==4)
        sprintf(queued,"{\"resp\":\"constantRead\",\"id\":%d,\"error\":{\"code\":4}}",id);
    else if (confirm && scenario==14 && confirms==1)
        sprintf(queued,"{\"resp\":\"constantRead\",\"id\":%d,\"result\":",id);
    else if (cap)
        sprintf(queued,"{\"resp\":\"constantRead\",\"id\":%d,\"result\":{\"constant\":{\"dev\":{\"macAddr\":\"%s\",\"pixPorts\":%d,\"pwrBanksIn\":%d,\"pwrOut\":%s}}}}",id,mac,ports,banks,power ? "true" : "false");
    else if (scenario==11)
        sprintf(queued,"{\"resp\":\"statisticRead\",\"id\":%d,\"result\":{\"statistic\":{\"dev\":{\"temp\":{\"current\":0}}}}}",id);
    else
        sprintf(queued,"{\"resp\":\"statisticRead\",\"id\":%d,\"result\":{\"statistic\":{\"dev\":{\"temp\":{\"current\":%d},\"bankVolt\":[24200]},\"pixPwrOuts\":{\"fuseGood\":[true,false],\"stat\":[\"Good\",\"OvrCur\"]}}}}",id,((scenario==7 && ms>=6500) || scenario==2) ? 31 : 27);
    due=ms+500;
}
void sleep(int delay) {
    ms+=delay;
    if (due>=0 && ms>=due) { strcpy(reply,queued); due=-1; }
    /* After same-run rearm, a late former matching reply may overwrite the file. */
    if (scenario==7 && ms==6750 && id_count>=2)
        sprintf(reply,"{\"resp\":\"statisticRead\",\"id\":%d,\"result\":{\"statistic\":{\"dev\":{\"temp\":{\"current\":99}}}}}",ids[1]);
    if ((scenario==1 || scenario==7) && ms>=3250 && ms<6500 && values[0]!=0) violation=1;
    if (scenario==12 && ms>=12000 && ms<25000 && values[0]!=0) violation=1;
    if (ms>=40000) longjmp(done,1);
}
#define fopen host_fopen
#include PXL_DRIVER_SOURCE
int main(int argc,char **argv) {
    int ok=0;
    if (argc!=2) return 2;
    scenario=atoi(argv[1]);
    strcpy(reply,"{\"resp\":\"statisticRead\",\"id\":2,\"result\":{\"statistic\":{\"dev\":{\"temp\":{\"current\":99}}}}}");
#ifdef HOST_CANDIDATE
    if (scenario==15) px_ids_consumed=15999999;
#endif
    if (!setjmp(done)) px_run();
    switch (scenario) {
        case 0: ok=publications>=3 && confirms>=publications; break;
        case 1: ok=publications==1 && requests==3 && values[0]==0 && values[1]==-9999; break;
        case 2: case 3: case 4: case 16: case 17: ok=publications==0 && requests==3 && values[0]==0; break;
        case 5: case 6: case 13: case 14: ok=publications>=1 && last_publication>=15000; break;
        case 7: ok=publications>=2 && fresh_b>=1 && values[0]==1 && values[1]==31; break;
        case 8: ok=publications==0 && requests<=2 && values[0]==0; break;
        case 9: ok=publications>=2 && last_publication>=5500; break;
        case 10: ok=publications==0 && requests==3 && values[0]==0; break;
        case 11: ok=publications>=3 && publications==fresh_zero; break;
        case 12: ok=publications>=2 && last_publication>=25000; break;
        case 15: ok=publications==0 && requests==1 && values[0]==0; break;
        case 18: ok=publications>=2 && last_publication>=6500; break;
    }
    ok=ok && !violation;
    printf("{\"case\":%d,\"passed\":%d,\"requests\":%d,\"confirmations\":%d,\"publications\":%d,\"last_publication_ms\":%d,\"violation\":%d}\n",
           scenario,ok,requests,confirms,publications,last_publication,violation);
    return ok ? 0 : 1;
}
