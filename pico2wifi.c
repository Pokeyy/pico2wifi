#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"

#include "lwip/tcp.h"
#include "lwip/pbuf.h"


#define LED                     CYW43_WL_GPIO_LED_PIN

#define WIFI_SSID               "Frontier2672"
#define WIFI_PASS               "2608177775"

#define MAX_CLIENTS             3

// u16 comes from lwIP that adapts to whatever the platform has for 16-bit uint

int client_count = 0;

int cyw43_setup() {
    printf("Initializing CYW43...\n");
    sleep_ms(1000); // give time to see the message

    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
        printf("CYW43 init failed!\n");
        sleep_ms(2000);
        return -1;
    }
    printf("CYW43 initialized OK\n");
    sleep_ms(500);

    // Enable Wi-Fi Station mode
    cyw43_arch_enable_sta_mode();

    const int WIFI_RETRIES = 3;

    for (int attempt = 1; attempt <= WIFI_RETRIES; attempt++) {
        printf("Connecting to SSID: %s (Attempt %d/%d)\n", WIFI_SSID, attempt, WIFI_RETRIES);
        sleep_ms(500);

        int ret = cyw43_arch_wifi_connect_timeout_ms(WIFI_SSID, WIFI_PASS, CYW43_AUTH_WPA2_AES_PSK, 60000);
        if (ret == 0) {
            printf("Wi-Fi connected!\n");
            sleep_ms(500);

            // Get the first network interface (the Wi-Fi one)
            struct netif *netif = netif_list;
            if (netif) {
                const ip4_addr_t *addr = netif_ip4_addr(netif);
                printf("IP address: %s\n", ip4addr_ntoa(addr));
            } else {
                printf("No network interface found\n");
            }

            sleep_ms(2000); // pause so you can see the final output
            return 0; // success
        }

        printf("Wi-Fi connect failed with code %d\n", ret);
        sleep_ms(2000);
    }

    printf("Failed to connect after %d attempts.\n", WIFI_RETRIES);
    sleep_ms(2000);
    return 1; // failure
}



err_t my_recv_callback(void *arg, struct tcp_pcb *clpcb, struct pbuf *p, err_t err) {       // called when data arrives
    if (!p) {
        tcp_close(clpcb);
        return ERR_OK;
    }

    // Echo received data back
    tcp_write(clpcb, p->payload, p->len, TCP_WRITE_FLAG_COPY);      // write to client pcb, sending payload with length, data copied to memory
    tcp_output(clpcb);                                              // forces lwIP to push it immediately


    static bool led_on = false;
    led_on = !led_on;
    cyw43_arch_gpio_put(LED, led_on ? 1 : 0);
    pbuf_free(p);                                                   // free it afterwards
    
    return ERR_OK;
}

err_t my_recv_callback_new(void *arg, struct tcp_pcb *clpcb, struct pbuf *p, err_t err) {
    if (!p) {
        client_count--;
        printf("Client disconnected. Current clients: %d\n", client_count);
        tcp_close(clpcb);
        return ERR_OK;
    }

    char buffer[p->len + 1];                // allocate temp buffer, one byte longer than payload

    memcpy(buffer, p->payload, p->len);     // copy payload into buffer

    buffer[p->len] = '\0';

    size_t len = strlen(buffer);
    while (len > 0 && (buffer[len-1] == '\r' || buffer[len-1] == '\n')) {
        buffer[len-1] = '\0';
        len--;
    }

    if (strcmp(buffer, "LED ON") == 0) {
        cyw43_arch_gpio_put(LED, 1);
        tcp_write(clpcb, "LED ON OK\n", 10, TCP_WRITE_FLAG_COPY);
    }

    else if (strcmp(buffer, "LED OFF") == 0) {
        cyw43_arch_gpio_put(LED, 0);
        tcp_write(clpcb, "LED OFF OK\n", 10, TCP_WRITE_FLAG_COPY);
    }

    else if (strcmp(buffer, "STATUS") == 0) {
        struct netif *netif = netif_list;
        char ip_str[16] = "0.0.0.0";
        if (netif) { 
            const ip4_addr_t *addr = netif_ip4_addr(netif);
            strncpy(ip_str, ip4addr_ntoa(addr), sizeof(ip_str));
            ip_str[sizeof(ip_str)-1] = '\0';
        }

        uint32_t uptime_sec = to_ms_since_boot(get_absolute_time()) / 1000;
        char status_msg[128];
        sprintf(status_msg, "IP: %s\r\nUptime: %lds\r\nClients: %d\r\n", ip_str, uptime_sec, client_count);        // stores our print into status_msg to format into tcp_write

        tcp_write(clpcb, status_msg, strlen(status_msg), TCP_WRITE_FLAG_COPY);      // write to client pcb, sending payload with length, data copied to memory                                           // forces lwIP to push it immediately
    }

    pbuf_free(p);
    tcp_output(clpcb);   
}

err_t my_sent_callback(void *arg, struct tcp_pcb *clpcb, u16_t len) {
    // len = # of bytes ACK'd by client
    return ERR_OK;
}

void my_error_callback(void *arg, err_t err) {
    printf("TCP error: %d\n", err);
}

err_t my_poll_callback(void *arg, struct tcp_pcb *clpcb) {
    // Useful for retries, timeouts, periodic tasks like checking idle connections
    return ERR_OK;
}

err_t my_accept_callback(void *arg, struct tcp_pcb *new_pcb, err_t err) {
    client_count++;
    if (err != ERR_OK || new_pcb == NULL) {
        return ERR_VAL;     // something went wrong with binding
    }
    
    tcp_recv(new_pcb, my_recv_callback_new);
    tcp_sent(new_pcb, my_sent_callback);
    tcp_err(new_pcb, my_error_callback);
    tcp_poll(new_pcb, my_poll_callback, 4); // poll this function every 4 ticks

    printf("Client connected! Current clients: %d\n", client_count);
    return ERR_OK;
}



int main() {


    stdio_init_all();
    
    cyw43_setup();

    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);     // grab tcp socket object (protcol control block) that can take ipv4/6 
                                                                // returns errors if any problems or OK if none
    if (!pcb) {
        printf("Failed to create PCB\n");
        return -1;
    }             
    
    if (tcp_bind(pcb, IP_ADDR_ANY, 8080) != ERR_OK) {
        printf("Failed to bind\n");
        return -1;
    }

    struct tcp_pcb *listen_pcb = tcp_listen(pcb);               // takes pcb/socket that internally frees/adjusts resources, then returns 
                                                                // new PCB thats listening 

    if (!listen_pcb) {
        printf("Failed to listen\n");
        tcp_close(pcb);
        return -1;
    } 

    tcp_accept(listen_pcb, my_accept_callback);

    printf("Listening on port 8080..\n");

    while(true) {
        cyw43_arch_poll();
        sleep_ms(1);
    }
    
}


