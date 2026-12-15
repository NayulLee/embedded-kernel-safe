#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include "lcd_ioctl.h"

int main(void)
{
    char buf[80];
    int fd, c, i;

    fd = open("/dev/lcd", O_WRONLY);
    if (fd < 0) {
        printf("dev open error: /dev/lcd\n");
        return 1;
    }

    while (1) {
        printf("text ('|' = next line), 'icons', 'clear', 'exit'\n> ");
        fflush(stdout);

        if (fgets(buf, sizeof(buf), stdin) == NULL)
            break;
        if (strchr(buf, '\n') == NULL)
            while ((c = getchar()) != '\n' && c != EOF);
        buf[strcspn(buf, "\n")] = 0;

        if (strcmp(buf, "exit") == 0) {
            break;
        } else if (strcmp(buf, "clear") == 0) {
            if (ioctl(fd, LCD_CLEAR, 0) < 0)
                perror("ioctl");
        } else if (strcmp(buf, "icons") == 0) {
            const char demo[] = "\x01 LOCKED \x02 OPEN\nCODE: \x03\x03\x03_";
            if (write(fd, demo, sizeof(demo) - 1) < 0)
                perror("write");
        } else {
            for (i = 0; buf[i]; i++)
                if (buf[i] == '|')
                    buf[i] = '\n';
            if (write(fd, buf, strlen(buf)) < 0)
                perror("write");
        }
    }

    close(fd);
    return 0;
}