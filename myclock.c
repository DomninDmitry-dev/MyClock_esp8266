/**
 * Very basic example showing usage of access point mode and the DHCP server.
 * The ESP in the example runs a telnet server on 172.16.0.1 (port 23) that
 * outputs some status information if you connect to it, then closes
 * the connection.
 *
 * This example code is in the public domain.
 */
#include <espressif/esp_common.h>
#include <esp/uart.h>

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <FreeRTOS.h>
#include <task.h>

#include <esp8266.h>
#include <queue.h>
#include <lwip/api.h>

#include <lwip/err.h>
#include <lwip/sockets.h>
#include <lwip/sys.h>
#include <lwip/netdb.h>
#include <lwip/dns.h>
#include <ssid_config.h>
#include "espressif/user_interface.h"

#include "ota-tftp.h"
#include "rboot-api.h"

#include <esp/uart.h>
#include <espressif/esp_common.h>
#include <stdio.h>

#include "libs/ds18b20.h"
#include "libs/i2c.h"

/* Add extras/sntp component to makefile for this include to work */
#include "libs/sntp.h"
#include <time.h>

#include "help/clockTask.h"

#define APP_VER	4

#define CALLBACK_DEBUG

#ifdef CALLBACK_DEBUG
#define debug(s, ...) printf("%s: " s "\n", "Cb:", ## __VA_ARGS__)
#else
#define debug(s, ...)
#endif

#define vTaskDelayMs(ms)	vTaskDelay((ms)/portTICK_PERIOD_MS)
#define UNUSED_ARG(x)	(void)x

#define ECHO_PORT_1 50
#define ECHO_PORT_2 100
#define EVENTS_QUEUE_SIZE 100

#define MAX_SENSORS 1
#define RESCAN_INTERVAL 3
#define LOOP_DELAY_MS 250
#define SENSOR_GPIO 16

typedef struct {
	bool state;
	float temp;
} sensor_t;

//const int boiler = 4;
sensor_t temp_device = { false, 0 };

typedef enum { m_auto = 0, m_remote } modework_t;

#define ADDR_TEMP_DEVICE 0x790000027ce75128

QueueHandle_t xQueue_events;
typedef struct {
    struct netconn *nc;
    uint8_t type;
} netconn_events;

static const char * const auth_modes [] = {
    [AUTH_OPEN]         = "Open",
    [AUTH_WEP]          = "WEP",
    [AUTH_WPA_PSK]      = "WPA/PSK",
    [AUTH_WPA2_PSK]     = "WPA2/PSK",
    [AUTH_WPA_WPA2_PSK] = "WPA/WPA2/PSK"
};

const char str_help[] = {
		"status\n"
		"settime=hh:mm\n"
		"setdate=dd.mm.yyyy\n"
		"sntp\n"
		"blank/unBlank\n"
		"reboot\n"
		"=>"
};

/*
 * This function will be call in Lwip in each event on netconn
 */
static void netCallback(struct netconn *conn, enum netconn_evt evt, uint16_t length)
{
    //Show some callback information (debug)
    //debug("sock:%u\tsta:%u\tevt:%u\tlen:%u\ttyp:%u\tfla:%02X",
            //(uint32_t)conn, conn->state, evt, length, conn->type, conn->flags);

    netconn_events events ;

    //If netconn got error, it is close or deleted, dont do treatments on it.
    if (conn->pending_err) {
        return;
    }
    //Treatments only on rcv events.
    switch (evt) {
		case NETCONN_EVT_RCVPLUS:
			events.nc = conn ;
			events.type = evt ;
			break;
		default:
			return;
    }

    //Send the event to the queue
    xQueueSend(xQueue_events, &events, 100);
}

/*
 *  Initialize a server netconn and listen port
 */
static void set_tcp_server_netconn(struct netconn **nc, uint16_t port, netconn_callback callback)
{
    if(nc == NULL)
    {
        debug("%s: netconn missing .\n",__FUNCTION__);
        return;
    }
    *nc = netconn_new_with_callback(NETCONN_TCP, netCallback);
    if(!*nc) {
        debug("Status monitor: Failed to allocate netconn.\n");
        return;
    }
    netconn_set_nonblocking(*nc,NETCONN_FLAG_NON_BLOCKING);
    //netconn_set_recvtimeout(*nc, 10);
    netconn_bind(*nc, IP_ADDR_ANY, port);
    netconn_listen(*nc);
}

/*
 *  Close and delete a socket properly
 */
static void close_tcp_netconn(struct netconn *nc)
{
	debug("WiFi: tcp netconn close\n\r");
    nc->pending_err = ERR_CLSD; // It is hacky way to be sure than callback will don't do treatment on a netconn closed and deleted
    netconn_close(nc);
    netconn_delete(nc);
}

static void scan_done_cb(void *arg, sdk_scan_status_t status)
{
    char ssid[33]; // max SSID length + zero byte

    if (status != SCAN_OK)
    {
        debug("Error: WiFi scan failed\n");
        return;
    }

    struct sdk_bss_info *bss = (struct sdk_bss_info *)arg;
    // first one is invalid
    bss = bss->next.stqe_next;

    debug("\n----------------------------------------------------------------------------------\n");
    debug("                             Wi-Fi networks\n");
    debug("----------------------------------------------------------------------------------\n");

    while (NULL != bss)
    {
        size_t len = strlen((const char *)bss->ssid);
        memcpy(ssid, bss->ssid, len);
        ssid[len] = 0;

        debug("%32s (" MACSTR ") RSSI: %02d, security: %s\n", ssid,
            MAC2STR(bss->bssid), bss->rssi, auth_modes[bss->authmode]);

        bss = bss->next.stqe_next;
    }
}

static void socketsTask(void *pvParameters)
{
	uint8_t status  = 0;
	UNUSED_ARG(pvParameters);
	struct netconn *nc = NULL; // To create servers
	struct netbuf *netbuf = NULL; // To store incoming Data
	struct netconn *nc_in = NULL; // To accept incoming netconn
	char buf[128];
	char* buffer;
	uint16_t len_buf;
	netconn_events events;
	//struct ip_info static_ip_info;
	struct sdk_station_config config = {
		.ssid = WIFI_SSID,
		.password = WIFI_PASS,
		.bssid_set = 0
	};

	//gpio_enable(boiler, GPIO_OUTPUT);

	set_tcp_server_netconn(&nc, ECHO_PORT_1, netCallback);
	debug("Server netconn %u ready on port %u.\n",(uint32_t)nc, ECHO_PORT_1);
	set_tcp_server_netconn(&nc, ECHO_PORT_2, netCallback);
	debug("Server netconn %u ready on port %u.\n",(uint32_t)nc, ECHO_PORT_2);

	debug("\nssid: %s", config.ssid);
	debug("password: %s\n", config.password);

//	sdk_wifi_station_disconnect();
//	sdk_wifi_set_opmode(NULL_MODE);
//	vTaskDelay(500);
//	sdk_wifi_station_dhcpc_stop();
//	debug("dhcp status : %d", sdk_wifi_station_dhcpc_status());
//	//IP4_ADDR(&static_ip_info.ip, 10,42,0,200);
//	//IP4_ADDR(&static_ip_info.gw, 10,42,0,1);
//	IP4_ADDR(&static_ip_info.ip, 192,168,1,201);
//	IP4_ADDR(&static_ip_info.gw, 192,168,1,1);
//	IP4_ADDR(&static_ip_info.netmask, 255,255,255,0);
//	debug("static ip set status : %d", sdk_wifi_set_ip_info(STATION_IF, &static_ip_info));
//	vTaskDelay(500);
	sdk_wifi_set_opmode(STATION_MODE);
	sdk_wifi_station_set_config(&config);
	//sdk_wifi_station_connect();

	while (status != STATION_GOT_IP) {
		sdk_wifi_station_scan(NULL, scan_done_cb);
		vTaskDelayMs(5000);
		status = sdk_wifi_station_get_connect_status();
		debug("%s: status = %d\n\r", __func__, status );
		switch (status) {
			case STATION_WRONG_PASSWORD: {
				debug("WiFi: wrong password\n\r");
				break;
			}
			case STATION_NO_AP_FOUND: {
				debug("WiFi: AP not found\n\r");
				break;
			}
			case STATION_CONNECT_FAIL: {
				debug("WiFi: connection failed\r\n");
				break;
			}
			case STATION_GOT_IP: {
				debug("WiFi: Connected\n\r");
				break;
			}
		}
	}
	if (status == STATION_GOT_IP)
		while (1) {

		xQueueReceive(xQueue_events, &events, portMAX_DELAY); // Wait here an event on netconn

		if (events.nc->state == NETCONN_LISTEN) // If netconn is a server and receive incoming event on it
		{
			debug("Client incoming on server %u.\n", (uint32_t)events.nc);
			int err = netconn_accept(events.nc, &nc_in);
			if (err != ERR_OK)
			{
				if(nc_in)
					netconn_delete(nc_in);
			}
			debug("New client is %u.\n",(uint32_t)nc_in);
			ip_addr_t client_addr; //Address port
			uint16_t client_port; //Client port
			netconn_peer(nc_in, &client_addr, &client_port);
			snprintf(buf, sizeof(buf),
					"*Digital clock*\n"
					"Your address is %d.%d.%d.%d:%u.\r\n=>",
					ip4_addr1(&client_addr), ip4_addr2(&client_addr),
					ip4_addr3(&client_addr), ip4_addr4(&client_addr),
					client_port);
			netconn_write(nc_in, buf, strlen(buf), NETCONN_COPY);
		}
		else if(events.nc->state != NETCONN_LISTEN) // If netconn is the client and receive data
		{
			err_t err = (netconn_recv(events.nc, &netbuf));
			struct tm local;
			//debug("************ err = %d", err);
			switch (err) {
				case ERR_OK: { // data incoming ?
					do {
						netbuf_data(netbuf, (void*)&buffer, &len_buf);
						//netconn_write(events.nc, buffer, strlen(buffer), NETCONN_COPY);
						debug("Client %u send: %s\n",(uint32_t)events.nc, buffer);
						if (strstr(buffer, "help") != 0) {
							netconn_write(events.nc, str_help, strlen(str_help), NETCONN_COPY);
							debug("Help\n");
						} else if (strstr(buffer, "settime=") != 0) { // hh:mm
							char str[50] = "";
							local.tm_hour = atof(&buffer[8]);
							local.tm_min = atof(&buffer[11]);
							setTimeRemote(local);
							sprintf(str, "Time is set: %02d:%02d\n=>", local.tm_hour, local.tm_min);
							netconn_write(events.nc, str, strlen(str), NETCONN_COPY);
							debug("%s", str);
						} else if (strstr(buffer, "setdate=") != 0) { // dd.mm.yyyy
							char str[50] = "";
							local.tm_mday = atof(&buffer[8]);
							local.tm_mon = atof(&buffer[11]);
							local.tm_year = atof(&buffer[14]);
							setDateRemote(local);
							sprintf(str, "Date is set: %02d.%02d.%04d\n=>", local.tm_mday, local.tm_mon, local.tm_year);
							netconn_write(events.nc, str, strlen(str), NETCONN_COPY);
							debug("%s", str);
						} else if (strstr(buffer, "sntp") != 0) {
							startSntp();
							netconn_write(events.nc, "Start sntp...=>\n", strlen("Start sntp...=>\n"), NETCONN_COPY);
							debug("Start sntp...\n");
						} else if (strstr(buffer, "blank") != 0) {
							setBlank(true);
							netconn_write(events.nc, "Blanked\n=>", strlen("Blanked\n=>"), NETCONN_COPY);
							debug("Blanked\n");
						} else if (strstr(buffer, "unBlank") != 0) {
							setBlank(false);
							netconn_write(events.nc, "UnBlanked\n=>", strlen("UnBlanked\n=>"), NETCONN_COPY);
							debug("UnBlanked\n");
						} else if (strstr(buffer, "reboot") != 0) {
							netconn_write(events.nc, "Rebooting system...\n", strlen("Rebooting system...\n"), NETCONN_COPY);
							debug("Rebooting system...\n");
							sdk_system_restart();
						} else if (strstr(buffer, "status") != 0) {
							char str[500] = "";
							local = getDateTime();
							sprintf(str, "Ver: %d\n"
										"Device temperature: %.01f (%s)\n"
										"Date now: %04d-%02d-%02d %02d:%02d:%02d\n"
										"Blank: %s\n"
										"=>", APP_VER,
										temp_device.temp, temp_device.state ? "work" : "error",
										local.tm_year,
										local.tm_mon,
										local.tm_mday,
										local.tm_hour,
										local.tm_min,
										local.tm_sec,
										getBlank() ? "blank" : "unblank"
										);
							netconn_write(events.nc, str, strlen(str), NETCONN_COPY);
							debug("%s", str);
						} else {
							netconn_write(events.nc, "Error command=>\n", strlen("Error command=>\n"), NETCONN_COPY);
							debug("Error command\n");
						}
					}
					while (netbuf_next(netbuf) >= 0);
					netbuf_delete(netbuf);
					break;
				}
				case ERR_CONN: { // Not connected
					debug("Not connected netconn %u, close it \n",(uint32_t)events.nc);
					close_tcp_netconn(events.nc);
					break;
				}
				default: {
					debug("Error read netconn %u\n",(uint32_t)events.nc);
				}
			}
		}
	}
}

static void sensorTask(void *pvParameters)
{
    ds18b20_addr_t addrs[MAX_SENSORS];
    float temps[MAX_SENSORS];
    int sensor_count;

    // There is no special initialization required before using the ds18b20
    // routines.  However, we make sure that the internal pull-up resistor is
    // enabled on the GPIO pin so that one can connect up a sensor without
    // needing an external pull-up (Note: The internal (~47k) pull-ups of the
    // ESP8266 do appear to work, at least for simple setups (one or two sensors
    // connected with short leads), but do not technically meet the pull-up
    // requirements from the DS18B20 datasheet and may not always be reliable.
    // For a real application, a proper 4.7k external pull-up resistor is
    // recommended instead!)

    //gpio_set_pullup(SENSOR_GPIO, true, true);

    while(1) {
        // Every RESCAN_INTERVAL samples, check to see if the sensors connected
        // to our bus have changed.
        sensor_count = ds18b20_scan_devices(SENSOR_GPIO, addrs, MAX_SENSORS);

        if (sensor_count < 1) {
        	printf("\nNo sensors detected!\n");
          vTaskDelay(LOOP_DELAY_MS * 10 / portTICK_PERIOD_MS);
        } else {
        	printf("\n%d sensors detected:\n", sensor_count);
            // If there were more sensors found than we have space to handle,
            // just report the first MAX_SENSORS..
            if (sensor_count > MAX_SENSORS) sensor_count = MAX_SENSORS;

            // Do a number of temperature samples, and print the results.
            for (int8_t i = 0; i < RESCAN_INTERVAL; i++) {
                if (ds18b20_measure_and_read_multi(SENSOR_GPIO, addrs, sensor_count, temps) == false) {
                	printf("Temp error, sensor: %d\n", sensor_count);
                }
                for (int8_t j = 0; j < sensor_count; j++) {
                    // The DS18B20 address is a 64-bit integer, but newlib-nano
                    // printf does not support printing 64-bit values, so we
                    // split it up into two 32-bit integers and print them
                    // back-to-back to make it look like one big hex number.
                    //uint32_t addr0 = addrs[j] >> 32;
                    //uint32_t addr1 = addrs[j];
                    uint64_t addr = addrs[j];
                    float temp_c = temps[j];

                    //float temp_f = (temp_c * 1.8) + 32;
                    //printf("  Sensor %08x%08x reports %f deg C (%f deg F)\n", addr0, addr1, temp_c, temp_f);
                    switch (addr) {
						case ADDR_TEMP_DEVICE: {
							if ((uint32_t)temp_c == 0xffffffff) {
								temp_device.state = false;
							} else {
								temp_device.state = true;
								temp_device.temp = temp_c;
							}
							printf("Temp, addr: %08x%08x, state: %d, temp: %.01f\n",
									(uint32_t)(addr >> 32), (uint32_t)(addr), temp_device.state, temp_device.temp);
							break;
						}
                    }
                }
                printf("\n");
                // Wait for a little bit between each sample (note that the
                // ds18b20_measure_and_read_multi operation already takes at
                // least 750ms to run, so this is on top of that delay).
                vTaskDelay(LOOP_DELAY_MS / portTICK_PERIOD_MS);
            }
        }
    }
}

/*
 * Выбор порта для вывода Debug:
 * But if you really need to get printf to output to UART1 you can locally change the uart number in newlib_syscalls.c
	Or propose a feature to select what UART port is used for stdin/stdout.
 * https://github.com/SuperHouse/esp-open-rtos/issues/236
 * */

void user_init(void)
{
    //gpio_set_iomux_function(2, IOMUX_GPIO2_FUNC_UART1_TXD); // Убрал, что б не моргал светик!
    uart_set_baud(0, 115200);

    printf("============================ Start ==================================\n");
	debug("SDK version:%s, App version %d\n", sdk_system_get_sdk_version(), APP_VER);

	rboot_config conf = rboot_get_config();
	printf("OTA MyClock.\r\nCurrently running on flash slot %d / %d.\r\n",
		   conf.current_rom, conf.count);

	printf("Image addresses in flash:\r\n");
	for(int i = 0; i <conf.count; i++) {
		printf("%c%d: offset 0x%08x\r\n", i == conf.current_rom ? '*':' ', i, conf.roms[i]);
	}

	printf("Starting TFTP server...\n");
	ota_tftp_init_server(TFTP_PORT);

	//Create a queue to store events on netconns
	xQueue_events = xQueueCreate(EVENTS_QUEUE_SIZE, sizeof(netconn_events));
    xTaskCreate(socketsTask, "sockets", 512, NULL, 2, NULL);
    xTaskCreate(sensorTask, "sensor", 512, NULL, 2, NULL);
    xTaskCreate(clockTask, "clock", 512, NULL, 2, NULL);
}
