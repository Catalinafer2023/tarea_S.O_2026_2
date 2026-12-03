#include <iostream>
#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <thread>
#include <chrono>
#include <queue>

using namespace std;

std::vector<std::thread> hebrasCreadas;
thread_local int id_hebra = 0;

//Variables globales para modo cond
thread_local int turnoPropio = -1;
std::atomic<int> lectoresActivos(0);
std::atomic<int> escritoresActivos(0);
std::atomic<int> inconsistencias(0);
int lectoresSimultaneos = 0;
std::vector<int> parEvidencia;
std::atomic<int> lectoresActivosAtomic(0);
std::atomic<int> escritoresActivosAtomic(0);
std::atomic<int> inconsistenciasAtomic(0);
std::atomic<int> maxLectorasSimAtomic(0);

class ControlRW {
public:
    virtual ~ControlRW() = default;
    virtual void entrar_lectura() = 0;
    virtual void salir_lectura() = 0;
    virtual void entrar_escritura() = 0;
    virtual void salir_escritura() = 0;
};

enum class Tipo { Lectora, Escritora };
enum class Accion { Pide, Entra, Sale };

struct AnotacionTraza {
  int hebra;
  Tipo tipo;
  Accion accion;
  long turno;
};

struct Registro {
  long version = 0;
  long double_version = 0;
};

struct ContadoresAtomicos{
  uint64_t fallos_ocupado=0;
  uint64_t fallos_esc_esperando=0;
  uint64_t fallos_cas=0;
};

thread_local ContadoresAtomicos contadores_hebra;

enum class Politica { Lectores, Escritores, Fifo };

void imprimirTraza(vector<AnotacionTraza> anotaciones) {
  for(int i = 0; i < anotaciones.size(); i++) {
    AnotacionTraza anotacion = anotaciones[i];
    cout << i << ": [" << anotacion.hebra <<  "] ";
    if(anotacion.tipo == Tipo::Lectora) cout << "Lectora: ";
    else cout << "Escritora: ";
    if (anotacion.accion == Accion::Pide) cout << "pide ";
    else if(anotacion.accion == Accion::Entra) cout << "entra ";
    else cout << "sale ";
    if(anotacion.turno != -1)  cout << "con turno " << anotacion.turno;
    cout << "\n";
  }
}

bool verificar_traza(vector<AnotacionTraza> anotaciones, Politica politica) {
  int turno = 0;
  
  int lectorasPendientes = 0;
  int lectorasActivas = 0;

  int escritorasPendientes = 0;
  int escritorasActivas = 0;

  bool evidenciaEncontrada = false;
  for(int i = 0; i < anotaciones.size(); i++) {
    AnotacionTraza anotacion = anotaciones[i];
    Accion accionActual = anotacion.accion;
    // LECTORA - Regla general: No entra con una escritora activa
    if(anotacion.tipo == Tipo::Lectora) {
      if(accionActual == Accion::Pide) {
        lectorasPendientes++;

        // POLITICA LECTORAS - Si pide sin escritora activa, inmediatemente después se ejecuta su entra
        if(politica == Politica::Lectores && escritorasActivas == 0 && anotaciones[i+1].accion != Accion::Entra) {
          std::cout << "Error de política: Lectora no entra inmediatamente aunque no hay escritoras activas en posición " << i << "\n";
          return false;
        }

        // Evidencia ESCRITORAS
        if(politica == Politica::Escritores && escritorasPendientes > 0 && !evidenciaEncontrada) {
          for(int j = i+1; j < anotaciones.size(); j++) {
            if(anotaciones[j].accion == Accion::Entra) {
              if(anotaciones[j].tipo == Tipo::Escritora) {
                parEvidencia.push_back(i), parEvidencia.push_back(j);
                evidenciaEncontrada = true;
                break;
              }
              else {
                cout << "Error de política: Se ejecuta un escritor a pesar de tener lectores pendientes\n";
                return false;
              }
            }
          }
        }
        // Evidencia FIFO
        else if(politica == Politica::Fifo && !evidenciaEncontrada && (lectorasPendientes || escritorasPendientes)) {
          for(int j = i+1; j < anotaciones.size(); j++) {
            if(anotaciones[j].accion == Accion::Entra) {
              if(anotaciones[j].hebra == anotacion.hebra) {
                break;
              } else {
                evidenciaEncontrada = true;
                parEvidencia.push_back(i);
                break;
              }
            }
          }
        }
      } else if(accionActual == Accion::Entra) {
        if(escritorasActivas > 0) {
          std::cout << "Error: Lectora se ejecuta con una escritora activa en posición " << i << "\n";
          return false;
        }

        // POLITICA ESCRITORAS - No entra con escritoras pendientes
        else if (politica == Politica::Escritores && escritorasPendientes > 0) {
          std::cout << "Error de política: Lectora se ejectuta con una escritora pendiente en posición " << i << "\n";
          return false;
        }

        // POLITICA FIFO - Se entra en el orden correcto
        else if(politica == Politica::Fifo && anotacion.turno != turno) {
          std::cout << "Error de política: Lectora se ejecuta fuera de turno en posición " << i << "\n";
          return false;
        }

        if(lectorasActivas > 0) lectoresSimultaneos++;
        lectorasPendientes--;
        lectorasActivas++;
      } else {
        lectorasActivas--;
        if(anotacion.turno == turno) turno++;
      }
    }
    // ESCRITORA - Regla general: No entra con lectoras u otras escritoras activas
    else if (anotacion.tipo == Tipo::Escritora) {

      if(accionActual == Accion::Pide) {
        escritorasPendientes++;

        // Evidencia LECTORES
        if(politica == Politica::Lectores && lectorasPendientes > 0 && !evidenciaEncontrada) {
          for(int j = i+1; j < anotaciones.size(); j++) {
            if(anotaciones[j].accion == Accion::Entra) {
              if(anotaciones[j].tipo == Tipo::Lectora) {
                parEvidencia.push_back(i), parEvidencia.push_back(j);
                evidenciaEncontrada = true;
                break;
              }
              else {
                cout << "Error de política: Se ejecuta un escritor a pesar de tener lectores pendientes\n";
                return false;
              }
            }
          }
        }
      } else if(accionActual == Accion::Entra) {
        if(escritorasActivas > 0 || lectorasActivas > 0) {
          std::cout << "Error: Escritora se ejecuta con otras hebras activas en posición " << i << "\n";
          return false;
        }

        // POLITICA LECTORAS - No entra con lectoras pendientes
        if(politica == Politica::Lectores && lectorasPendientes > 0) {
          std::cout << "Error de política: Escritora se ejecuta con una lectora pendiente en posición " << i << "\n";
          return false;
        }

        // POLITICA FIFO - Se entra en el orden correcto
        else if(politica == Politica::Fifo && anotacion.turno != turno) {
          std::cout << "Error de política: Escritora de turno " << anotacion.turno << " se ejecuta en el turno de " << turno << "\n";
          return false;
        }

        escritorasPendientes--;
        escritorasActivas++;
      } else {
        escritorasActivas--;
        if(anotacion.turno == turno) turno++;
      }
    }
  }
  if(!evidenciaEncontrada) parEvidencia.clear();
  std::cout << "Se ejecutó sin errores\n";
  return true;
}

class MonitorRW : public ControlRW {
public:
    explicit MonitorRW(Politica p) {
      this->politica = p;
    };
    void entrar_lectura() override {
      std::unique_lock<std::mutex> lk(m);

      if(politica == Politica::Fifo) {
        turnoPropio = ++turnoTotal;
        turnoSiguiente.push(0);
      }

      AnotacionTraza t_Pide;
      t_Pide.hebra = id_hebra; t_Pide.tipo = Tipo::Lectora; t_Pide.accion = Accion::Pide; t_Pide.turno = turnoPropio;
      traza.push_back(t_Pide);

      ++lectoresEsperando;
      cvLectores.wait(lk, [&] {
        //Lectores: Se espera a que no haya escritores activos
        if(politica == Politica::Lectores) {
          return !escribiendo && escritoresActivos == 0;
        }
        //Escritores: Se espera a que nadie este escribiendo, y además que no haya escritores esperando
        else if (politica == Politica::Escritores) return !escribiendo && escritoresEsperando == 0 && escritoresActivos == 0;
        //FIFO: Se espera a que el turno actual se avance hasta llegar al propio
        else return turnoPropio == turnoActual && escritoresActivos == 0;
      });
      --lectoresEsperando;
      ++lectores;
      lectoresActivos++;
      
      AnotacionTraza t_Entra;
      t_Entra.hebra = id_hebra; t_Entra.tipo = Tipo::Lectora; t_Entra.accion = Accion::Entra; t_Entra.turno = turnoPropio;
      traza.push_back(t_Entra);
    }
    void salir_lectura() override {
      std::lock_guard<std::mutex> lk(m);
      if(politica == Politica::Fifo) {
        turnoActual++;
        turnoSiguiente.pop();
        if(turnoSiguiente.front() == 0) {
          cvLectores.notify_all();
        } else if (turnoSiguiente.front() == 1) {
          cvEscritores.notify_all();
        }
      }
      else if (--lectores == 0)
          cvEscritores.notify_one();
      lectoresActivos--;
      AnotacionTraza t_Sale;
      t_Sale.hebra = id_hebra; t_Sale.tipo = Tipo::Lectora; t_Sale.accion = Accion::Sale; t_Sale.turno = turnoPropio;
      traza.push_back(t_Sale);
    }
    void entrar_escritura() override {
      std::unique_lock<std::mutex> lk(m);

      if(politica == Politica::Fifo) {
        turnoPropio = ++turnoTotal;
        turnoSiguiente.push(1);
      }

      AnotacionTraza t_Pide;
      t_Pide.hebra = id_hebra; t_Pide.tipo = Tipo::Escritora; t_Pide.accion = Accion::Pide; t_Pide.turno = turnoPropio;
      traza.push_back(t_Pide);

      ++escritoresEsperando;
      cvEscritores.wait(lk, [&] {
        bool unicaHebra = lectoresActivos == 0 && escritoresActivos == 0;
        //Fifo: Se espera a que sea el turno actual y además que nadie este escribiendo ni leyendo
        if(politica == Politica::Fifo) return turnoPropio == turnoActual && unicaHebra;
        //Lectores y Escritores: Se espera a que nadie este escribiendo y nadie este leyendo
        else if(politica == Politica::Escritores) return !escribiendo && lectores == 0 && unicaHebra;
        else return !escribiendo && lectores == 0 && lectoresEsperando == 0 && unicaHebra;
      });
      --escritoresEsperando;
      escribiendo = true;
      escritoresActivos++;

      AnotacionTraza t_Entra;
      t_Entra.hebra = id_hebra; t_Entra.tipo = Tipo::Escritora; t_Entra.accion = Accion::Entra; t_Entra.turno = turnoPropio;
      traza.push_back(t_Entra);
    }
    void salir_escritura() override {
      std::lock_guard<std::mutex> lk(m);
      escribiendo = false;
      // Lectores: Al terminar un escritor, todos los lectores esperando tienen el paso para escribir, si no hay ningún lector esperando pasa a escribir el siguiente
      if(politica == Politica::Lectores) {
        if (lectoresEsperando > 0)
          cvLectores.notify_all();
        else
          cvEscritores.notify_one();
      }
      // Escritores: Si hay escritores esperando, se le cede el paso a uno de ellos. De lo contrario se le avisa a todos los lectores
      else if (politica == Politica::Escritores) {
        if (escritoresEsperando > 0)
            cvEscritores.notify_one();
        else
            cvLectores.notify_all();
      }
      //Fifo: Se incrementa el turno actual, se quita el elemento correspondiente a la hebra actual en la lista y se avisa según el siguiente
      else {
        turnoActual++;
        turnoSiguiente.pop();
        if(turnoSiguiente.front() == 0) {
          cvLectores.notify_all();
        } else if (turnoSiguiente.front() == 1) {
          cvEscritores.notify_all();
        }
      }
      escritoresActivos--;

      AnotacionTraza t_Sale;
      t_Sale.hebra = id_hebra; t_Sale.tipo = Tipo::Escritora; t_Sale.accion = Accion::Sale; t_Sale.turno = turnoPropio;
      traza.push_back(t_Sale);
    }
    std::vector<AnotacionTraza> obtener_traza() {
      std::lock_guard<std::mutex> lk(m);
      vector<AnotacionTraza> copiaTraza;
      for(int i = 0; i < traza.size();i++) {
        copiaTraza.push_back(traza[i]);
      }
      return copiaTraza;
    }
private:
  Politica politica;
  std::mutex m;
  std::vector<AnotacionTraza> traza;
  std::condition_variable cvLectores, cvEscritores, cvTraza;

  queue<int> turnoSiguiente;
  int turnoTotal = -1;
  int turnoActual = 0;
  
  int lectores = 0;
  int escritoresEsperando = 0;
  int lectoresEsperando = 0;
  bool escribiendo = false;
  int trazaEsperando = 0;
};

class ControlAtomicoRW : public ControlRW {
  public:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

    ControlAtomicoRW() : estado(0) {}

    void entrar_lectura() override {
      std::uint64_t esperado = estado.load();
      while (true) {
        std::uint64_t esc_act = (esperado >> SHIFT_ESC_ACT) & 1ULL;
        std::uint64_t esc_esp = (esperado >> SHIFT_ESC_ESP) & MASK_16;
        if (esc_act != 0ULL) {
          contadores_hebra.fallos_ocupado++;
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }

      if(esc_esp != 0ULL){
        contadores_hebra.fallos_esc_esperando++;
        std::this_thread::yield();
        esperado=estado.load();
        continue;
      }
        std::uint64_t nuevo = esperado + 1ULL;
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
        contadores_hebra.fallos_cas++;
      }
    }

    void salir_lectura() override {
      estado.fetch_sub(1ULL);
    }

    void entrar_escritura() override {
      estado.fetch_add(1ULL << SHIFT_ESC_ESP);
      std::uint64_t esperado = estado.load();
      while (true) {
        std::uint64_t lec_act = esperado & MASK_16;
        std::uint64_t esc_act = (esperado >> SHIFT_ESC_ACT) & 1ULL;
        if (lec_act != 0ULL || esc_act != 0ULL) {
          contadores_hebra.fallos_ocupado++;
          std::this_thread::yield();
          esperado = estado.load();
          continue;
        }
        std::uint64_t nuevo = (esperado - (1ULL << SHIFT_ESC_ESP)) | (1ULL << SHIFT_ESC_ACT);
        if (estado.compare_exchange_weak(esperado, nuevo)) {
          return;
        }
        contadores_hebra.fallos_cas++;
      }
    }

    void salir_escritura() override {
      estado.fetch_sub(1ULL << SHIFT_ESC_ACT);
    }

    void acumular_estadistica_hebras(){
      std::lock_guard<std::mutex> lk(mtx_stats);
      totales.fallos_ocupado += contadores_hebra.fallos_ocupado;
      totales.fallos_esc_esperando += contadores_hebra.fallos_esc_esperando;
      totales.fallos_cas += contadores_hebra.fallos_cas;
      contadores_hebra = ContadoresAtomicos{};
    }

    ContadoresAtomicos obtener_estadisticas(){
      return totales;
    }

  private:
    static constexpr std::uint64_t MASK_16       = 0xFFFFULL;
    static constexpr unsigned int  SHIFT_ESC_ACT = 16;
    static constexpr unsigned int  SHIFT_ESC_ESP = 17;

    std::atomic<std::uint64_t> estado;
    std::mutex mtx_stats;
    ContadoresAtomicos totales;
};

// Cada rama de lectura espera a que el monitor le de su turno, luego, lee cuantas veces diga K antes de ceder su turno
void correrLecturaMonitor(MonitorRW* rw, int K, int dur, Registro* reg, int id) {
  id_hebra = id;
  for(int i = 0; i < K; i++) {
    rw->entrar_lectura();
    if(reg->double_version != 2 * reg->version) inconsistencias++;
    rw->salir_lectura();
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
  }
}

// Cada rama de escritura espera a que el monitor le de su turno, luego, escribe cuantas veces diga K antes de ceder su turno
void correrEscrituraMonitor(MonitorRW* rw, int K, int dur, Registro* reg, int id) {
  id_hebra = id;
  for(int i = 0; i < K; i++) {
    rw->entrar_escritura();
    reg->version++;
    reg->double_version = 2 * reg->version;
    rw->salir_escritura();
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
  }
}

static void actualizadorMaxLectorasAtomic (int actuales){
  int prev = maxLectorasSimAtomic.load(std::memory_order_relaxed);
  while (actuales > prev && !maxLectorasSimAtomic.compare_exchange_weak(prev, actuales, std::memory_order_relaxed)) {
  }
}

void correrLecturaAtomica(ControlAtomicoRW* rw, int K, int dur, Registro* reg, int id){
  id_hebra = id;
  for(int i=0; i<K; i++){
    rw->entrar_lectura();
    int act_lec= lectoresActivosAtomic.fetch_add(1, std::memory_order_acq_rel) + 1;
    actualizadorMaxLectorasAtomic(act_lec);
    if(escritoresActivosAtomic.load(std::memory_order_acquire) != 0) 
    inconsistenciasAtomic.fetch_add(1, std::memory_order_relaxed);
    if(reg->double_version != 2 * reg->version)
      inconsistenciasAtomic.fetch_add(1, std::memory_order_relaxed);
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
    lectoresActivosAtomic.fetch_sub(1, std::memory_order_acq_rel);
    rw->salir_lectura();
  }
  rw->acumular_estadistica_hebras();
};

void correrEscrituraAtomica(ControlAtomicoRW* rw, int K, int dur, Registro* reg, int id){
  id_hebra = id;
  for(int i=0; i<K; i++){
    rw->entrar_escritura();
    int act_esc = escritoresActivosAtomic.fetch_add(1, std::memory_order_acq_rel) + 1;
    if(act_esc != 1 || lectoresActivosAtomic.load(std::memory_order_acquire) != 0){
      inconsistenciasAtomic.fetch_add(1, std::memory_order_relaxed);
    }
    reg->version++;
    reg->double_version = 2 * reg->version;
    if(dur > 0) std::this_thread::sleep_for(std::chrono::microseconds(dur));
    escritoresActivosAtomic.fetch_sub(1, std::memory_order_acq_rel);
    rw->salir_escritura();
  }
  rw->acumular_estadistica_hebras();
};

int main(int argc, char *argv[]) {
  /*

  INPUT USUARIO
  ./rw <modo> <politica> <L> <E> <K> <dur_lec_us> <dur_esc_us> [notraza]

  modo : cond/atomic
  politica : lectores/escritores/fifo
  L : Numero de Lectores : L >= 1
  E : Numero de Escritores : E >= 1
  L + E <= 1000

  K : Operaciones por Hebra >= 1

  */
  if(argc >= 8) {
    string argModo = argv[1];
    string argPolitica = argv[2];
    int argLectores = stoi(argv[3]);
    int argEscritores = stoi(argv[4]);
    int argOpPorHebra = stoi(argv[5]);
    int argDurLec = stoi(argv[6]);
    int argDurEsc = stoi(argv[7]);

    if(argLectores < 1 || argEscritores < 1) {
      cout << "La cantidad de lectores y escritores debe ser al menos 1\n";
      return 1;
    } if(argLectores + argEscritores > 1000) {
      cout << "No puede haber más de 1000 escritores y lectores en total\n";
      return 1;
    } if(argOpPorHebra < 1) {
      cout << "Debe haber al menos una operación por hebra\n";
      return 1;
    } if(argDurLec < 0 || argDurEsc < 0) {
      cout << "Las duraciones deben ser de al menos 0\n";
      return 1;
    }

    //Para el modo que usa el Monitor
    if(argModo.compare("cond") == 0) {
      // Se decide y almacena la politica que eligió el usuario para crear un monitor que la siga
      Politica polFinal;
      if(argPolitica.compare("lectores") == 0) {
        polFinal = Politica::Lectores;
      } else if(argPolitica.compare("escritores") == 0) {
        polFinal = Politica::Escritores;
      } else if (argPolitica.compare("fifo") == 0) {
        polFinal = Politica::Fifo;
      } else {cout << "Politicas: <lectores>, <escritores>, <fifo>"; return 1;}

      // Se crea el monitor y se llama a simular todas las operaciones con los parámetros del usuario
      MonitorRW rw = MonitorRW(polFinal);
      Registro reg;
      reg.version = 0; reg.double_version = 0;
      
      // Se corren la cantidad de hebras especificadas por el input del usuario
      for(int i = 0; i < argLectores;i++) {
        hebrasCreadas.push_back(thread(correrLecturaMonitor, &rw, argOpPorHebra, argDurLec, &reg, i));
      }
      for(int i = 0; i < argEscritores;i++) {
        hebrasCreadas.push_back(thread(correrEscrituraMonitor, &rw, argOpPorHebra, argDurEsc, &reg, i+argLectores));
      }

      // Las hebras son almacenadas en un vector para poder crear una cantidad arbitraria y poder cerrarlas correctamente
      for(auto& thread : hebrasCreadas) {
        if(thread.joinable()) thread.join();
      }
      
      vector<AnotacionTraza> trazaFinal = rw.obtener_traza();
      bool mostrarTraza = true;
      if(argc >= 9) {
        string traza = argv[8];
        if(traza.compare("notraza") == 0) {
          mostrarTraza = false;
        }
      }
      
      bool politica_ok = verificar_traza(trazaFinal, polFinal);
      bool verificacion_correcto = reg.version == argEscritores * argOpPorHebra && reg.double_version == argEscritores * argOpPorHebra * 2;
      if(mostrarTraza) {
        imprimirTraza(trazaFinal);

        if(!parEvidencia.empty()) {
          if(polFinal == Politica::Lectores) std::cout << "Evidencia: A pesar de estar pendiente la escritora de la línea " << parEvidencia[0] << ", se ejecuta primero las lectoras que vayan llegando de " << parEvidencia[1] << " hasta que dejen de llegar lectoras\n";
          else if(polFinal == Politica::Escritores) std::cout << "Evidencia: A pesar de estar pendiente la lectora de la línea " << parEvidencia[0] << ", se ejecuta primero las escritoras que vayan llegando de " << parEvidencia[1] << " hasta que dejen de llegar escritoras\n";
          else std::cout << "Evidencia: A pesar de haber pedido en la línea " << parEvidencia[0] << " no se ejecuta hasta que salgan todos los que poseen turnos anteriores\n";
        }
        else std::cout << "No se halló evidencia\n";
      }
      
      cout << "\n----RESUMEN----\nModo: cond (Monitor)\tPolítica: ";
      if(polFinal == Politica::Lectores) cout << "Prioridad a lectores\n";
      else if(polFinal == Politica::Escritores) cout << "Prioridad a escritores\n";
      else cout << "Cola first in first out\n";
      
      cout << "Lectoras simultáneas=" << lectoresSimultaneos << "    ";
      cout << "politica_ok=";
      if(politica_ok) cout << "SI    "; else cout << "NO    ";
      cout << "verificacion_correcto=";
      if(verificacion_correcto) cout << "SI    "; else cout << "NO    ";
      cout << "Inconsistencias=" << inconsistencias << "\n\n";

      cout << "Lectores: " << argLectores << ", Escritores: " << argEscritores << ", con " << argOpPorHebra << " operaciones cada uno\n";
      cout << "Registro: " << reg.version << " Registro doble: " << reg.double_version << "\n";
    }
    else if (argModo.compare("atomic") == 0) {
      if(argPolitica.compare("escritores")!=0){
        cout << "Modo atomic solo soporta politica de escritores\n";
        return 1;
      }

      lectoresActivosAtomic.store(0);
      escritoresActivosAtomic.store(0);
      inconsistenciasAtomic.store(0);
      maxLectorasSimAtomic.store(0);

      ControlAtomicoRW rw;
      Registro reg;
      reg.version = 0;
      reg.double_version = 0;

      for(int i=0; i<argLectores; i++){
        hebrasCreadas.push_back(thread(correrLecturaAtomica, &rw, argOpPorHebra, argDurLec, &reg, i));
      }
      for(int i=0; i<argEscritores; i++){
        hebrasCreadas.push_back(thread(correrEscrituraAtomica, &rw, argOpPorHebra, argDurEsc, &reg, i+argLectores));
      }
      for(auto& thread : hebrasCreadas) {
        if(thread.joinable()) thread.join();
      }

      ContadoresAtomicos totales = rw.obtener_estadisticas();
      long versionesperada= static_cast<long>(argEscritores) * static_cast<long>(argOpPorHebra);
      long dobleEsperada= 2L * versionesperada;
      bool verificacion_correcto= (reg.version == versionesperada) && (reg.double_version == dobleEsperada) && (inconsistenciasAtomic.load() == 0);
      cout << "\nRESUMEN\nModo: atomic\tPolítica: Prioridad a escritores\n";
      cout << "Max lectoras simultáneas=" << maxLectorasSimAtomic.load() << "    ";
      cout << "verificacion_correcto=" << (verificacion_correcto ? "SI    " : "NO    ");
      cout << "Inconsistencias=" << inconsistenciasAtomic.load() << "\n\n";
      cout << "Lectores: " << argLectores << ", Escritores: " << argEscritores
           << ", con " << argOpPorHebra << " operaciones cada uno\n";
      cout << "Registro: " << reg.version << " (esperado: " << versionesperada << ") "
           << "Registro doble: " << reg.double_version << " (esperado: " << dobleEsperada << ")\n";
      cout << "Fallos ocupado: " << totales.fallos_ocupado
           << " | Fallos escritores esperando: " << totales.fallos_esc_esperando
           << " | Fallos CAS: " << totales.fallos_cas << "\n";
    }
    else {cout << "Modos: <cond>, <atomic>";}
  }
  else {cout << "./rw <modo> <politica> <L> <E> <K> <dur_lec_us> <dur_esc_us> [notraza]\n";}
  
  return 0;
}