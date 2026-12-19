/*
 * nettest: is there internet, layer by layer: DNS (getaddrinfo, via mDNSResponder), TCP to port 80, then
 * an HTTPS GET through NSURLSession (CFNetwork + TLS, what apps use).
 *   nettest [HOST] [URL]      default: apple.com, https://www.apple.com/library/test/success.html
 */
#import <Foundation/Foundation.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	@autoreleasepool {
		const char *host = argc > 1 ? argv[1] : "apple.com";
		NSString *url = argc > 2 ? [NSString stringWithUTF8String:argv[2]] : @"https://www.apple.com/library/test/success.html";
		if (!url) {
			fprintf(stderr, "nettest: invalid UTF-8 URL\n");
			return 2;
		}
		NSURL *nsurl = [NSURL URLWithString:url];
		if (!nsurl) {
			fprintf(stderr, "nettest: invalid URL '%s'\n", argv[2]);
			return 2;
		}
		setvbuf(stdout, NULL, _IONBF, 0);

		struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res = NULL;
		NSDate *t0 = [NSDate date];
		int e = getaddrinfo(host, "80", &hints, &res);
		if (e) {
			printf("dns %s: %s (%.0f ms)\n", host, gai_strerror(e), -t0.timeIntervalSinceNow * 1000);
		} else {
			char a[64];
			inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr, a, sizeof(a));
			printf("dns %s: %s (%.0f ms)\n", host, a, -t0.timeIntervalSinceNow * 1000);
			int s = socket(AF_INET, SOCK_STREAM, 0);
			if (s < 0) {
				printf("tcp %s:80: socket: %s\n", a, strerror(errno));
			} else {
				struct timeval tv = { 5, 0 };
				setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
				t0 = [NSDate date];
				int c = connect(s, res->ai_addr, res->ai_addrlen);
				printf("tcp %s:80: %s (%.0f ms)\n", a, c ? strerror(errno) : "connected", -t0.timeIntervalSinceNow * 1000);
				close(s);
			}
			freeaddrinfo(res);
		}

		dispatch_semaphore_t sem = dispatch_semaphore_create(0);
		t0 = [NSDate date];
		NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
		cfg.timeoutIntervalForRequest = 15;
		NSURLSession *sess = [NSURLSession sessionWithConfiguration:cfg];
		[[sess dataTaskWithURL:nsurl
				completionHandler:^(NSData *d, NSURLResponse *r, NSError *err) {
			if (err)
				printf("https: %s\n", err.description.UTF8String);
			else {
				long code = [r isKindOfClass:[NSHTTPURLResponse class]] ? (long)((NSHTTPURLResponse *)r).statusCode : -1;
				printf("https: HTTP %ld, %lu bytes (%.0f ms): %.80s\n", code,
				       (unsigned long)d.length, -t0.timeIntervalSinceNow * 1000,
				       [[[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] UTF8String] ?: "");
			}
			dispatch_semaphore_signal(sem);
		}] resume];
		if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) != 0)
			printf("https: no answer in 20 s\n");
		[sess invalidateAndCancel];
	}
	return 0;
}
