#include "../../include/rotary_event.h" // 헤더 경로 수정
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

int main(void)
{
	struct rotary_event event;
	int fd = open("/dev/rotary_encoder", O_RDONLY);

	if (fd < 0) {
		perror("open rotary_encoder");
		return 1;
	}
	for (;;) {
		ssize_t n = read(fd, &event, sizeof(event));
		if (n < 0 && errno == EINTR)
			continue;
		if (n != sizeof(event)) {
			if (n < 0)
				perror("read");
			else
				fprintf(stderr, "Incomplete rotary event\n");
			break;
		}
		printf("%llu ns  %s\n", (unsigned long long)event.timestamp_ns,
		       event.action == ROTARY_CLICK ? "CLICK" :
		       event.action == ROTARY_CW ? "CW" : "CCW");
		fflush(stdout);
	}
	close(fd);
	return 1;
}
