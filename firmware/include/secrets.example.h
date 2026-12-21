#ifndef IDLINE_SECRETS_H
#define IDLINE_SECRETS_H

// Copia este archivo como `firmware/include/secrets.h` y completa tus credenciales reales.
// `include/secrets.h` esta en `firmware/.gitignore` y NUNCA debe subirse al repositorio.

namespace idline {
namespace secrets {

constexpr const char* kWifiSsid    = "YOUR_WIFI_SSID";
constexpr const char* kWifiPass    = "YOUR_WIFI_PASSWORD";

// URL HTTPS del backend Django
constexpr const char* kApiUrl      = "https://your-host.example.com/api/datos/";

// Token compartido entre el ESP32 y el backend Django (env: IDLINE_API_TOKEN)
// Debe coincidir exactamente con el token configurado en el servidor.
// Generar con: openssl rand -hex 32
constexpr const char* kApiToken    = "REPLACE_WITH_LONG_RANDOM_TOKEN";

// Contrasena para actualizaciones OTA (ArduinoOTA).
// Si se deja vacia (""), OTA no se iniciara por seguridad.
constexpr const char* kOtaPassword = "REPLACE_WITH_OTA_PASSWORD";

// Certificado raiz CA en formato PEM para validar TLS de kApiUrl.
// NO uses setInsecure(). Para PythonAnywhere / Let's Encrypt, usa el certificado raiz
// oficial correspondiente (por ejemplo, ISRG Root X1).
// Recuerda que el ESP32 sincroniza la hora por NTP antes de validar el certificado.
constexpr const char* kRootCaPem = R"EOF(
-----BEGIN CERTIFICATE-----
REPLACE_WITH_ROOT_CA_CERTIFICATE_PEM
-----END CERTIFICATE-----
)EOF";

} // namespace secrets
} // namespace idline

#endif // IDLINE_SECRETS_H
