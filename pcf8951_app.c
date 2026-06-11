#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

#define DEV_PATH "/dev/pcf8591"

int main(int argc, char *argv[])
{
    int fd;
    char rbuf[64];
    ssize_t n;

    if(argc != 2)
    {
        fprintf(stderr, "Usage: %s <channel 0~3>\n", argv[0]); 
        exit(1);
    }
    
    fd = open(DEV_PATH, O_RDWR);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    
    n = write(fd,argv[1],strlen(argv[1]));
    if(n < 0)
    {
        perror("write");
        close(fd);
        return 1;
    }
    /*
     * ADC 값 read
     */
    memset(rbuf, 0, sizeof(rbuf));

    n = read(fd, rbuf, sizeof(rbuf) - 1);
    if (n < 0) {
        perror("read");
        close(fd);
        return 1;
    }

    rbuf[n] = '\0';
    printf("ADC read: %s", rbuf);

    close(fd);
    return 0;
}