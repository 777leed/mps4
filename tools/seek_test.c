/* Exercise the player's real local file reader and preview worker.
 * The test clip is red, green, then blue for ten seconds each. */
#include <assert.h>
#include "../player/player.c"

void osd_log(const char *fmt, ...) { (void)fmt; }

static void expect_color(SeekPreview *p,double target,int shift)
{
    preview_request(p,target);
    for (int i=0;i<1000;i++) {
        pthread_mutex_lock(&p->lock);
        if (p->ready==p->request) {
            assert(p->valid);
            uint32_t pixel=p->pixels[PRE_W*(PRE_H/2)+PRE_W/2];
            pthread_mutex_unlock(&p->lock);
            printf("%.1fs: %08x\n",target,pixel);
            assert(((pixel>>shift)&255)>180);
            return;
        }
        pthread_mutex_unlock(&p->lock);
        usleep(10000);
    }
    assert(0 && "seek timeout");
}

int main(int argc,char **argv)
{
    assert(argc==2);
    SeekPreview *p=preview_start(argv[1],0);
    assert(p);
    expect_color(p,2,16);
    expect_color(p,22,0);
    expect_color(p,12,8);
    for (int i=0;i<40;i++) preview_request(p,i%25);
    expect_color(p,0,16);
    preview_request(p,20);
    preview_stop(p);
    return 0;
}
