#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Ethernet.h>
#include <ModbusEthernet.h>
#include "Adafruit_VL53L0X.h"
#include "Adafruit_SSD1306.h"


// I2C and DRUM defines

#define I2C_SDA_PIN 5
#define I2C_SCL_PIN 4
volatile int distance = 0;
Adafruit_VL53L0X lox = Adafruit_VL53L0X();
Adafruit_SSD1306 display(128, 64, &Wire, -1);
SemaphoreHandle_t i2c_mutex;


// SPI and Ethernet defines
const int CS_PIN   = 10;
const int MOSI_PIN = 11;
const int MISO_PIN = 13;
const int SCK_PIN  = 12;
byte mac[] = { 0xAB, 0xCD, 0xDE, 0xAD, 0xBE, 0xEF };

// Modbus defines
IPAddress motor_ip(192, 168, 1, 50);  
ModbusEthernet mb;

const uint16_t SEW_REG_CONTROL_WORD = 0; 
const uint16_t SEW_REG_SPEED_WORD   = 1; 
const uint16_t SEW_REG_STATUS_WORD  = 10;

// Dynamic State Variables
volatile uint16_t currentControlWord = 0x0006; // Default to STOP
volatile uint16_t currentTargetSpeed = 0;
uint16_t motorStatus = 0;
bool mbBusy = false;
String rxLine = "";

// Modbus Callbacks
bool cbWrite(Modbus::ResultCode event, uint16_t transactionId, void* data) {
    mbBusy = false; return true;
}
bool cbRead(Modbus::ResultCode event, uint16_t transactionId, void* data) {
    mbBusy = false; return true;
}

void oled_task(void *pvParameters){
    while(1){

        display.clearDisplay();
        display.setTextSize(1);
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0,0);
        
        display.printf("Distance: %d mm", distance);
        if (xSemaphoreTake(i2c_mutex, portMAX_DELAY)) {
            display.display(); 
            xSemaphoreGive(i2c_mutex); 
        }
        
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void tof_task(void *pvParameters){
    while (1) {
        VL53L0X_RangingMeasurementData_t measure;
        if (xSemaphoreTake(i2c_mutex, portMAX_DELAY)) {
            lox.rangingTest(&measure, false);
            xSemaphoreGive(i2c_mutex); 
        }
        
        if ((measure.RangeStatus != 4) && (measure.RangeMilliMeter <= 2000)) {  
            distance = measure.RangeMilliMeter;
            //Serial.printf("Distance (mm): %d\n", distance);
        } else {
            distance = -1; 
            //Serial.printf("Out of range\n");
        }


        vTaskDelay(pdMS_TO_TICKS(50)); 
    }
}

void modbus_task(void *pvParameters) {
    while(1) {
        if (!mb.isConnected(motor_ip)) mb.connect(motor_ip);

        if (!mbBusy && mb.isConnected(motor_ip)) {
            static uint8_t step = 0;
            mbBusy = true;
            
            switch (step) {
                case 0: mb.writeHreg(motor_ip, SEW_REG_CONTROL_WORD, currentControlWord, cbWrite); step = 1; break;
                case 1: mb.writeHreg(motor_ip, SEW_REG_SPEED_WORD, currentTargetSpeed, cbWrite); step = 2; break;
                case 2: mb.readHreg(motor_ip, SEW_REG_STATUS_WORD, &motorStatus, 1, cbRead); step = 0; break;
            }
        }
        
        mb.task(); 
        vTaskDelay(pdMS_TO_TICKS(10)); 
    }
}


void setup() {
    Serial.begin(115200);
    
    SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN, CS_PIN);
    Ethernet.init(CS_PIN); 
    if (Ethernet.begin(mac) == 0) {
        Serial.println("DHCP Failed.");
        while(1) { delay(10); }
    }
    mb.client();

    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    i2c_mutex = xSemaphoreCreateMutex();

    if (!lox.begin(VL53L0X_I2C_ADDR, false, &Wire)) {
        Serial.println("Failed to boot VL53L0X");
        while (1) { delay(10); }
    }

    if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
        Serial.println(F("SSD1306 allocation failed"));
        while (1) { delay(10); }
    }

    xTaskCreatePinnedToCore(modbus_task, "modbus_task", 8192, NULL, 1, NULL, 0);
    xTaskCreatePinnedToCore(tof_task, "tof_task", 4096, NULL, 1, NULL, 1);
    xTaskCreatePinnedToCore(oled_task, "oled_task", 4096, NULL, 1, NULL, 1);

    Serial.println("System Ready. Commands: enable, stop, vel <n>, stat");
}

void loop() {

    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (rxLine.length() > 0) {
                rxLine.trim();
                
                if (rxLine.equalsIgnoreCase("enable")) {
                    currentControlWord = 0x000F;
                    Serial.println("Motor Enabled");
                } 
                else if (rxLine.equalsIgnoreCase("stop") || rxLine.equalsIgnoreCase("disable")) {
                    currentControlWord = 0x0006;
                    currentTargetSpeed = 0;
                    Serial.println("Motor Stopped");
                } 
                else if (rxLine.startsWith("vel ")) {
                    currentTargetSpeed = rxLine.substring(4).toInt();
                    Serial.printf("Target Speed set to: %d\n", currentTargetSpeed);
                } 
                else if (rxLine.equalsIgnoreCase("stat")) {
                    Serial.printf("Status: %d | Cmd Speed: %d | Dist: %d mm\n", motorStatus, currentTargetSpeed, distance);
                } 
                else {
                    Serial.println("Unknown command");
                }
                
                rxLine = "";
            }
        } else {
            rxLine += c;
        }
    }
    
    // Yield time to RTOS
    vTaskDelay(pdMS_TO_TICKS(10));
}
