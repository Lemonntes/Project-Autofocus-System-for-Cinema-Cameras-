
#include <AccelStepper.h>
#include <math.h>

// ======================================
// 1. НАСТРОЙКИ ШАГОВОГО ДВИГАТЕЛЯ
// ======================================

// ULN2003:
// IN1 -> D4
// IN2 -> D5
// IN3 -> D6
// IN4 -> D7

AccelStepper motor(
  AccelStepper::HALF4WIRE,
  4, 6, 5, 7
);

// Полушагов на оборот выходного вала
const float STEPS_PER_REV = 4096.0;

// Скорость: полушагов в секунду
const float MAX_SPEED = 500.0;

// Ускорение: полушагов/с^2
const float ACCELERATION = 250.0;

// Направление вращения:
//  1  - обычное
// -1  - противоположное
const int MOTOR_DIRECTION = 1;

// Минимальное изменение цели, полушаги
const long STEP_THRESHOLD = 20;

// Переключатель автофокуса: D8 замыкается на GND
const byte FOCUS_SWITCH_PIN = 8;
bool focusEnabled = false;

// ======================================
// 2. НАСТРОЙКИ TF-LUNA
// ======================================

const int MIN_DISTANCE = 50;
const int MAX_DISTANCE = 500;

// Интервал обновления положения
const unsigned long UPDATE_MS = 300;

// Максимальный возраст измерения
const unsigned long DATA_TIMEOUT = 1000;

// Буфер UART
byte lidarFrame[9];
byte frameIndex = 0;

// Медианный фильтр
const byte FILTER_SIZE = 5;

int distances[FILTER_SIZE];
byte filterIndex = 0;
byte filterCount = 0;

unsigned long lastMeasurement = 0;
unsigned long lastUpdate = 0;

// ======================================
// 3. РАСЧЕТ УГЛА ПО РАССТОЯНИЮ
// ======================================

float calculateAngle(float d) {

  // Дробно-рациональная функция
  float phi =
    721.17 * (d - 30.5) / (d + 3.355);

  return phi;
}

// ======================================
// 4. ПЕРЕВОД УГЛА В ШАГИ
// ======================================

long calculateSteps(float d) {

  float angle = calculateAngle(d);

  long steps = lround(
    angle * STEPS_PER_REV / 360.0
  );

  return MOTOR_DIRECTION * steps;
}

// ======================================
// 5. ДОБАВЛЕНИЕ ИЗМЕРЕНИЯ
// ======================================

void addMeasurement(int distance) {

  distances[filterIndex] = distance;

  filterIndex++;
  if (filterIndex >= FILTER_SIZE) {
    filterIndex = 0;
  }

  if (filterCount < FILTER_SIZE) {
    filterCount++;
  }

  lastMeasurement = millis();
}

// ======================================
// 6. МЕДИАННЫЙ ФИЛЬТР
// ======================================

int getFilteredDistance() {

  if (filterCount < FILTER_SIZE) {
    return -1;
  }

  int sorted[FILTER_SIZE];

  for (byte i = 0; i < FILTER_SIZE; i++) {
    sorted[i] = distances[i];
  }

  // Сортировка
  for (byte i = 0; i < FILTER_SIZE - 1; i++) {
    for (byte j = i + 1; j < FILTER_SIZE; j++) {
      if (sorted[j] < sorted[i]) {
        int temp = sorted[i];
        sorted[i] = sorted[j];
        sorted[j] = temp;
      }
    }
  }

  return sorted[FILTER_SIZE / 2];
}

// ======================================
// 7. ОБРАБОТКА КАДРА TF-LUNA
// ======================================

void processFrame() {

  byte checksum = 0;

  for (byte i = 0; i < 8; i++) {
    checksum += lidarFrame[i];
  }

  if (checksum != lidarFrame[8]) {
    return;
  }

  int distance =
    lidarFrame[2] |
    (lidarFrame[3] << 8);

  int strength =
    lidarFrame[4] |
    (lidarFrame[5] << 8);

  // Отбрасываем некорректные данные
  if (strength == 0 || strength == 65535) {
    return;
  }

  if (distance < MIN_DISTANCE ||
      distance > MAX_DISTANCE) {
    return;
  }

  addMeasurement(distance);
}

// ======================================
// 8. ЧТЕНИЕ UART ЛИДАРА
// ======================================

void readLidar() {

  while (Serial.available() > 0) {

    byte b = Serial.read();

    // Первый байт заголовка
    if (frameIndex == 0) {
      if (b != 0x59) {
        continue;
      }
    }

    // Второй байт заголовка
    if (frameIndex == 1 && b != 0x59) {
      frameIndex = (b == 0x59) ? 1 : 0;
      continue;
    }

    lidarFrame[frameIndex] = b;
    frameIndex++;

    // Получен полный кадр (9 байтов)
    if (frameIndex == 9) {
      frameIndex = 0;
      processFrame();
    }
  }
}

// ======================================
// 9. ОБНОВЛЕНИЕ ЦЕЛЕВОГО ПОЛОЖЕНИЯ
// ======================================

void updateFocus() {

  unsigned long now = millis();

  // Обновляем цель раз в 300 мс
  if (now - lastUpdate < UPDATE_MS) {
    return;
  }

  lastUpdate = now;

  // Достаточно ли измерений?
  if (filterCount < FILTER_SIZE) {
    return;
  }

  // Не используем устаревшие измерения
  if (now - lastMeasurement > DATA_TIMEOUT) {
    return;
  }

  int distance = getFilteredDistance();

  if (distance < MIN_DISTANCE ||
      distance > MAX_DISTANCE) {
    return;
  }

  // Абсолютная координата мотора
  long targetSteps = calculateSteps(distance);

  // Текущая установленная цель
  long previousTarget = motor.targetPosition();

  // Игнорируем слишком малые изменения
  if (labs(targetSteps - previousTarget)
      < STEP_THRESHOLD) {
    return;
  }

  // Задаём новую абсолютную координату
  motor.moveTo(targetSteps);
}

// ======================================
// 10. НАСТРОЙКА
// ======================================

void setup() {

  // Встроенный светодиод
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  // Переключатель с внутренней подтяжкой к питанию
  pinMode(FOCUS_SWITCH_PIN, INPUT_PULLUP);

  // Настройка двигателя
  motor.setMaxSpeed(MAX_SPEED);
  motor.setAcceleration(ACCELERATION);

  // Объектив вручную установлен в 0
  motor.setCurrentPosition(0);

  // Питание катушек при запуске отключено
  motor.disableOutputs();

  // UART TF-Luna
  Serial.begin(115200);
}

// ======================================
// 11. ОСНОВНОЙ ЦИКЛ
// ======================================


void loop() {

  // Получаем расстояние от TF-Luna
  readLidar();

  // LOW — автофокус включен, HIGH — выключен
  bool switchEnabled = (digitalRead(FOCUS_SWITCH_PIN) == LOW);

  if (!switchEnabled) {
    if (focusEnabled) {
      // Отменяем незавершенное движение, сохраняя выполненные шаги.
      // setCurrentPosition также сбрасывает скорость и цель двигателя.
      motor.setCurrentPosition(motor.currentPosition());
    }

    focusEnabled = false;
    motor.disableOutputs();
    digitalWrite(LED_BUILTIN, LOW);
    return;
  }

  if (!focusEnabled) {
    focusEnabled = true;
    // Разрешаем сразу пересчитать цель после включения.
    lastUpdate = millis() - UPDATE_MS;
  }

  // Рассчитываем новое положение объектива
  updateFocus();

  // Если необходимо перемещение
  if (motor.distanceToGo() != 0) {

    // Включаем питание обмоток двигателя
    motor.enableOutputs();

    // Выполняем шаги
    motor.run();

    // Светодиод горит при движении
    digitalWrite(LED_BUILTIN, HIGH);

  } else {

    // Отключаем питание обмоток
    motor.disableOutputs();

    // Выключаем светодиод
    digitalWrite(LED_BUILTIN, LOW);
  }
}
