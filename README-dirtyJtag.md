# Suporte ao DirtyJTAG no openocd-esp32

Este documento descreve o driver `dirtyjtag` adicionado a este fork do OpenOCD
(`openocd-esp32`, v0.12.0-esp32-20260831), como compilar e instalar, exemplos
de uso e os problemas encontrados.

Adaptador usado nos testes: Raspberry Pi Pico com o firmware
[pico-dirtyJtag](https://github.com/phdussud/pico-dirtyJtag/), depurando um
ESP32 (original, dual-core, rev. v3.1) por JTAG externo.

## Contexto

O OpenOCD oficial e o `openocd-esp32` não trazem driver para o DirtyJTAG. O
repositório [DirtyJTAG](https://github.com/dirtyjtag/DirtyJTAG) contém só o
firmware do adaptador. Existe um fork do OpenOCD com driver
([jeanthom/openocd-dirtyjtag](https://github.com/jeanthom/openocd-dirtyjtag),
marcado como WIP), mas ele está defasado em relação à API atual.

O driver deste repositório (`src/jtag/drivers/dirtyjtag.c`) é derivado do
driver do fork do jeanthom, atualizado para a API atual do OpenOCD e conferido
com o protocolo do firmware (`src/cmd.c` do DirtyJTAG). O copyright original
(Jean THOMAS, 2020, GPL-2.0-or-later) está mantido no cabeçalho do arquivo. O
firmware do Pico é um port do DirtyJTAG e usa o mesmo protocolo. Os testes
foram feitos só com o Pico.

### Origem do código

Fontes usadas:

| Repositório | Commit | Uso |
|---|---|---|
| [jeanthom/openocd-dirtyjtag](https://github.com/jeanthom/openocd-dirtyjtag) | `569944a0` (2020-03-29, "Remove unused write TMS function") | driver original `src/jtag/drivers/dirtyjtag.c` e `tcl/interface/dirtyjtag.cfg`, base deste driver |
| [dirtyjtag/DirtyJTAG](https://github.com/dirtyjtag/DirtyJTAG) | `43530a0` | firmware: protocolo em `src/cmd.c` e `src/jtag.c`, endpoints e VID:PID em `src/usb.c` e `src/usb.h` |
| [phdussud/pico-dirtyJtag](https://github.com/phdussud/pico-dirtyJtag/) | não registrado | firmware usado no Pico; pinagem do README |

Como o código foi obtido:

```sh
git clone https://github.com/jeanthom/openocd-dirtyjtag.git
cd openocd-dirtyjtag
git checkout 569944a0
git grep -il dirtyjtag     # arquivos que tocam no driver:
                           # configure.ac, src/jtag/drivers/Makefile.am,
                           # src/jtag/drivers/dirtyjtag.c, src/jtag/interfaces.c,
                           # tcl/interface/dirtyjtag.cfg
```

O fork é baseado no OpenOCD de 2020, e a API mudou desde então. Por isso o
driver não foi aplicado como patch. O arquivo foi reescrito sobre a mesma
estrutura, e o registro no build foi refeito nos arquivos atuais deste
repositório (ver "O que foi alterado").

Mudanças em relação ao driver original:

- API atual do OpenOCD: `transport_ids`/`transport_preferred_id` no lugar de
  `transports = jtag_only`, `execute_queue(struct jtag_command *)`,
  `enum tap_state` no lugar de `tap_state_t`, `adapter driver` no `.cfg` no
  lugar de `interface`;
- erros de USB retornados como `ERROR_JTAG_DEVICE_ERROR` no lugar de `assert`;
- `printf` de depuração removidos;
- TRST e SRST tratados como ativos em nível baixo;
- estado do TAP correto depois do scan (o original deixava `DREXIT1`);
- pacotes de `CMD_XFER` com até 62 bytes e `EXTEND_LENGTH` para mais de 255
  bits (o original usava 30 bytes fixos);
- último bit do scan lido com `CMD_CLK | READOUT` no mesmo pacote, no lugar de
  `CMD_SETSIG` seguido de `CMD_GETSIG`;
- sequências de TMS agrupadas em `CMD_CLK` (uma transferência por bloco de
  bits iguais), no lugar de dois `CMD_SETSIG` por bit.

## O que foi alterado

Arquivos novos:

| Arquivo | Função |
|---|---|
| `src/jtag/drivers/dirtyjtag.c` | Driver USB (libusb), VID:PID `1209:C0CA` |
| `tcl/interface/dirtyjtag.cfg` | Configuração de interface (`adapter driver dirtyjtag`, 1000 kHz) |

Arquivos alterados (registro do driver no build):

| Arquivo | Alteração |
|---|---|
| `configure.ac` | entrada `dirtyjtag` em `USB1_ADAPTERS` (opção `--enable-dirtyjtag`) |
| `src/jtag/drivers/Makefile.am` | `if DIRTYJTAG` adiciona `dirtyjtag.c` |
| `src/jtag/drivers/CMakeLists.txt` | `BUILD_DIRTYJTAG` adiciona `dirtyjtag.c` |
| `src/jtag/interface.h` | `extern struct adapter_driver dirtyjtag_adapter_driver;` |
| `src/jtag/interfaces.c` | driver incluído na lista `adapter_drivers` (ordem alfabética) |
| `cmake/BuildOptions.cmake` | `option(BUILD_DIRTYJTAG ... ON)` |
| `cmake/config.h.in` | `#cmakedefine01 BUILD_DIRTYJTAG` |
| `cmake/configure.cmake` | desliga `BUILD_DIRTYJTAG` quando não há libusb1 |

Outros arquivos alterados (não ligados ao driver):

| Arquivo | Alteração |
|---|---|
| `Makefile.am` | `guess-rev.sh $(srcdir)`: versão certa no `esp_version.cfg` instalado (ver "Problemas", item 4) |
| `.gitignore` | ignora `tcl/target/esp_version.cfg`, gerado pelo `make install` |
| `AGENTS.md` | instruções para agentes de código |

### Protocolo (resumo)

Endpoints bulk: `0x01` (host para adaptador) e `0x82` (adaptador para host),
pacotes de até 64 bytes, terminados por `CMD_STOP` (0x00) quando menores que 64.

| Comando | Uso no driver |
|---|---|
| `CMD_FREQ` (0x02) | velocidade em kHz (1 a 1500) |
| `CMD_XFER` (0x03) | desloca bits com TMS=0; dados MSB primeiro, por isso o driver inverte a ordem dos bits de cada byte |
| `CMD_SETSIG` (0x04) | TRST e SRST |
| `CMD_CLK` (0x06) | pulsos de TCK com TMS/TDI fixos; com o bit `0x80` devolve o TDO |

Um scan DR/IR é feito assim: movimento de TMS até SHIFT, `CMD_XFER` para todos
os bits menos o último, e `CMD_CLK` com leitura para o último bit, que sai de
SHIFT quando o estado final é outro.

## Compilar e instalar

Use o autotools. O build com CMake deste projeto fixa `/usr/local` no binário
(caminho dos scripts e destino da instalação), então não serve para instalar em
outro prefixo.

Dependências: autoconf, automake, libtool, libusb-1.0 (headers) e as demais
dependências normais do OpenOCD.

```sh
cd openocd-esp32                 # raiz deste repositório
./bootstrap                      # gera configure e Makefile.in (ignorados pelo git)

PREFIX=$HOME/opt/openocd-dirtyJtag   # destino da instalação (exemplo)
SRC=$PWD
mkdir -p ../build-openocd && cd ../build-openocd
$SRC/configure --prefix=$PREFIX --enable-dirtyjtag
make -j$(nproc)
make install
```

O `configure` deve listar `DirtyJTAG (STM32F1 based) JTAG probe  yes`.

Depois da instalação, confira o arquivo de versão (ver "Problemas"):

```sh
cat $PREFIX/share/openocd/scripts/target/esp_version.cfg
```

Para usar sem digitar o caminho, adicione ao `~/.bashrc` ou `~/.zshrc`:

```sh
export PATH="$HOME/opt/openocd-dirtyJtag/bin:$PATH"
```

## Ligação Pico para ESP32

Pinos padrão do pico-dirtyJtag (podem ser mudados em `dirtyJtagConfig.h`):

| Sinal | GPIO do Pico | Pino do Pico | ESP32 |
|---|---|---|---|
| TDI | GPIO16 | 21 | GPIO12 (MTDI) |
| TDO | GPIO17 | 22 | GPIO15 (MTDO) |
| TCK | GPIO18 | 24 | GPIO13 (MTCK) |
| TMS | GPIO19 | 25 | GPIO14 (MTMS) |
| RST (SRST) | GPIO20 | 26 | EN (opcional) |
| GND | GND | 3, 8, 13... | GND |

O ESP32 usa 3,3 V, igual ao Pico. O GPIO12 é pino de strapping (seleciona a
tensão do flash) e precisa estar em nível baixo no boot. Se o ESP32 não iniciar
com o adaptador ligado, desconecte o TDI durante o reset.

## Exemplos de uso

Os comandos abaixo partem do diretório de instalação (`$PREFIX`, no exemplo
`~/opt/openocd-dirtyJtag`). Com o `PATH` ajustado, troque `./bin/openocd` por
`openocd`.

Teste rápido, sem abrir servidores (roda e sai):

```sh
./bin/openocd -c "set _ONLYCPU 1" -f interface/dirtyjtag.cfg \
    -c "transport select jtag" -f target/esp32.cfg \
    -c "init; halt; reg pc; shutdown"
```

Saída esperada (resumo):

```
JTAG tap: esp32.tap0 tap/device found: 0x120034e5 (mfg: 0x272 (Tensilica) ...)
[esp32] Examination succeed
[esp32] Target halted, PC=0x400D079A, debug_reason=00000000
[esp32] Chip revision v3.1
```

Sessão de depuração (servidores GDB, telnet e Tcl abertos):

```sh
./bin/openocd -c "set _ONLYCPU 1" -f interface/dirtyjtag.cfg \
    -c "transport select jtag" -f target/esp32.cfg
```

Portas padrão: GDB 3333, telnet 4444, Tcl 6666. Para mudá-las (por exemplo, se
a 4444 estiver ocupada):

```sh
./bin/openocd -c "set _ONLYCPU 1" \
    -c "gdb port 3334" -c "telnet port 4445" -c "tcl port 6667" \
    -f interface/dirtyjtag.cfg -c "transport select jtag" -f target/esp32.cfg
```

Comandos pelo telnet (`telnet localhost 4444`):

```
halt
reg pc
resume
```

Só verificar se o adaptador enxerga o chip (sem configuração de target):

```sh
./bin/openocd -f interface/dirtyjtag.cfg -c "adapter speed 1000" \
    -c "transport select jtag" -c "jtag newtap x cpu -irlen 4" \
    -c init -c scan_chain -c shutdown
```

O IDCODE do ESP32 é `0x120034e5`. O `-irlen 4` desse teste é só para o
OpenOCD aceitar uma cadeia qualquer, não reflete o IR real do chip.

Velocidade: o `dirtyjtag.cfg` usa 1000 kHz. O firmware aceita até 1500 kHz.
Para mudar, use `adapter speed <kHz>` depois do `-f interface/dirtyjtag.cfg`.

Para ESP32 com dois núcleos (se o `cpu1` responder), use `esp32.cfg` sem o
`set _ONLYCPU 1`.

### Depurar um programa com o GDB

Exemplo: projeto ESP-IDF `blink` (pisca o LED no GPIO2), incluído em
`contrib/dirtyjtag-example/`. Compile com `idf.py build` e grave pela serial
(`idf.py -p <porta> flash`). O GDB precisa do `.elf` que está gravado no chip
(`build/blink.elf`).

**Terminal 1: OpenOCD.** No setup dos testes a porta 4444 (telnet) estava
ocupada por outro programa, então as portas são alteradas. O
`ESP_FLASH_SIZE 0` evita a sondagem de flash ao conectar o GDB (ver
"Problemas", itens 11 e 12).

```sh
cd $PREFIX
./bin/openocd -c "set _ONLYCPU 1" -c "set ESP_FLASH_SIZE 0" \
    -c "gdb port 3334" -c "telnet port 4445" -c "tcl port 6667" \
    -f interface/dirtyjtag.cfg -c "transport select jtag" -f target/esp32.cfg
```

Espere `Listening on port 3334 for gdb connections` e `Target halted`.

**Terminal 2: GDB.** Use o GDB do chip, `xtensa-esp32-elf-gdb`, e não o
`xtensa-esp-elf-gdb-no-python` (ver "Problemas", item 13).

```sh
# ative o ambiente do ESP-IDF (coloca o GDB no PATH), por exemplo:
#   source ~/.espressif/<versão>/activate_idf_<versão>.sh   (instalador EIM)
#   . $IDF_PATH/export.sh                                    (instalação manual)
cd contrib/dirtyjtag-example
xtensa-esp32-elf-gdb build/blink.elf \
    -ex "set remotetimeout 20" \
    -ex "target extended-remote :3334"
```

Ou, com o `gdbinit` do exemplo (conecta, faz `mon reset halt` e tenta parar
em `app_main`; nos testes o breakpoint se perdeu no reset, ver
"Comportamentos observados"):

```sh
xtensa-esp32-elf-gdb -x gdbinit build/blink.elf
```

Ao conectar, o GDB para na tarefa idle do FreeRTOS, o que é normal (a CPU
espera uma interrupção enquanto o `blink` dorme no `vTaskDelay`):

```
0x4008491e in esp_cpu_wait_for_intr () at .../esp_hw_support/cpu.c:64
```

Para não repetir as opções, ponha no `~/.gdbinit`:

```
set remotetimeout 20
set remote hardware-breakpoint-limit 2
```

### Sessão testada: ver o LED acender pelo GDB

Código do `blink` (`main/blink_main.c`), para referência dos números de linha:

```c
 9  void app_main(void) {
10      PIN_FUNC_SELECT(IO_MUX_GPIO2_REG, PIN_FUNC_GPIO);
11      REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG + LED * 4, SIG_GPIO_OUT_IDX);
12      REG_WRITE(GPIO_ENABLE_W1TS_REG, 1 << LED);
13
14      for (;;) {
15          REG_WRITE(GPIO_OUT_W1TS_REG, 1 << LED);  // acende
16          vTaskDelay(pdMS_TO_TICKS(500));
17          REG_WRITE(GPIO_OUT_W1TC_REG, 1 << LED);  // apaga
18          vTaskDelay(pdMS_TO_TICKS(500));
19      }
20  }
```

Sequência que funcionou:

```
(gdb) delete                       # remove breakpoints antigos (responda y)
(gdb) hbreak blink_main.c:15       # breakpoint de hardware permanente
(gdb) c
Thread 3 "main" hit Breakpoint ..., app_main () at .../blink_main.c:15
15          REG_WRITE(GPIO_OUT_W1TS_REG, 1 << LED);
(gdb) x/wx 0x3ff44004              # GPIO_OUT_REG antes da linha executar
0x3ff44004: 0x00000000             # LED apagado
(gdb) next                         # executa a linha 15
(gdb) x/wx 0x3ff44004
0x3ff44004: 0x00000004             # bit 2 = 1: LED aceso (visível na placa)
(gdb) c                            # para de novo na linha 15, na próxima volta
```

O breakpoint para **antes** de a linha executar. Por isso o primeiro `x/wx`
mostra o LED apagado.

Para ver o LED alternar a cada `c`, use os dois breakpoints de hardware:

```
(gdb) delete
(gdb) hbreak blink_main.c:15       # antes de acender
(gdb) hbreak blink_main.c:17       # antes de apagar
(gdb) c                            # para na 15 (LED apagado)
(gdb) c                            # para na 17 (LED aceso)
(gdb) x/wx 0x3ff44004              # 0x00000004
```

### Comandos úteis do GDB

Os exemplos usam o `blink`. Abreviações aceitas pelo GDB entre parênteses.

**Conexão e controle da sessão**

| Comando | O que faz |
|---|---|
| `target extended-remote :3334` | conecta ao OpenOCD (porta GDB configurada); modo recomendado pelo OpenOCD |
| `target remote :3334` | modo simples; funciona, mas o OpenOCD avisa `Prefer GDB command "target extended-remote"` |
| `set remotetimeout 20` | espera até 20 s por resposta; evita erros na conexão |
| `set remote hardware-breakpoint-limit 2` | avisa o GDB do limite do ESP32 |
| `detach` | desconecta e deixa o programa rodando |
| `quit` (`q`) | sai do GDB |
| `Ctrl+C` | para o programa em execução |

**Comandos do OpenOCD pelo GDB (`monitor`, abreviado `mon`)**

| Comando | O que faz |
|---|---|
| `mon reset halt` | reinicia o chip e para no vetor de reset (ROM, `0x40000400`) |
| `mon reset run` | reinicia o chip e deixa rodar |
| `mon halt` / `mon resume` | para / continua pelo OpenOCD |
| `mon reg pc` | lê o PC pelo OpenOCD |
| `mon mdw 0x3ff44004` | lê uma palavra de 32 bits pelo OpenOCD |
| `mon bp` | lista os breakpoints que o OpenOCD instalou |
| `flushregs` | descarta o cache de registradores do GDB; use após `mon reset halt` |

**Execução**

| Comando | O que faz |
|---|---|
| `continue` (`c`) | continua até um breakpoint ou `Ctrl+C` |
| `next` (`n`) | próxima linha, sem entrar em funções |
| `step` (`s`) | próxima linha, entrando em funções |
| `finish` | executa até sair da função atual |
| `until 18` | executa até a linha 18 |
| `stepi` (`si`) / `nexti` (`ni`) | uma instrução de máquina |

**Breakpoints** (com `ESP_FLASH_SIZE 0`, só de hardware, no máximo 2)

| Comando | O que faz |
|---|---|
| `hbreak blink_main.c:15` | breakpoint de hardware **permanente** na linha 15 |
| `thb app_main` | breakpoint de hardware **temporário**: apagado após o primeiro acerto |
| `info breakpoints` (`i b`) | lista os breakpoints |
| `delete` (`d`) | apaga todos; `delete 2` apaga o número 2 |
| `disable 2` / `enable 2` | desliga / liga sem apagar |
| `watch variavel` | para quando a variável muda (usa um dos 2 watchpoints de hardware) |

Não use `break` (breakpoint de software): sem banco de flash o OpenOCD não
consegue gravá-lo no código em flash.

**Código e pilha**

| Comando | O que faz |
|---|---|
| `list` (`l`) | mostra o código ao redor da linha atual |
| `list blink_main.c:10,20` | mostra as linhas 10 a 20 |
| `backtrace` (`bt`) | pilha de chamadas |
| `frame 1` / `up` / `down` | muda o quadro da pilha examinado |
| `info frame` | detalhes do quadro atual |
| `info line *0x400d4417` | arquivo e linha de um endereço |
| `disassemble` | código de máquina da função atual |

**Variáveis, registradores e memória**

| Comando | O que faz |
|---|---|
| `print variavel` (`p`) | valor de uma variável; `p/x` em hexadecimal |
| `info locals` | variáveis locais |
| `info args` | argumentos da função |
| `set var variavel = 0` | altera uma variável |
| `info registers` (`i r`) | todos os registradores; `i r pc` só o PC |
| `x/wx 0x3ff44004` | uma palavra (32 bits) em hexadecimal |
| `x/4wx 0x3ff44000` | quatro palavras a partir do endereço |
| `x/10i $pc` | 10 instruções a partir do PC |
| `set {int}0x3ff44008 = 4` | escreve na memória; aqui `GPIO_OUT_W1TS_REG`, acende o LED |
| `display/x *(int*)0x3ff44004` | mostra o valor a cada parada |

Registradores de GPIO do ESP32 usados no `blink` (bit 2 = GPIO2 = LED):

| Endereço | Registrador | Uso |
|---|---|---|
| `0x3ff44004` | `GPIO_OUT_REG` | estado atual das saídas |
| `0x3ff44008` | `GPIO_OUT_W1TS_REG` | escrever 1 no bit liga a saída |
| `0x3ff4400c` | `GPIO_OUT_W1TC_REG` | escrever 1 no bit desliga a saída |
| `0x3ff44020` | `GPIO_ENABLE_REG` | bit em 1 = pino configurado como saída |

Estes endereços vêm do manual de referência técnica do ESP32. Os valores de
`GPIO_OUT_REG` (0 antes, 4 depois da linha 15) foram vistos na sessão
testada. Os demais endereços não foram testados.

**Tarefas do FreeRTOS**

| Comando | O que faz |
|---|---|
| `info threads` | lista as tarefas (só as do `cpu0` com `_ONLYCPU 1`) |
| `thread 3` | passa a examinar a tarefa 3 (no teste, `"main"`) |
| `thread apply all bt` | backtrace de todas as tarefas |

### Comportamentos observados na sessão

- **`thb` só para uma vez.** No teste, o primeiro `c` parou na linha 15 e o
  segundo seguiu até o `Ctrl+C`. É o comportamento normal do breakpoint
  temporário. Para parar em toda volta do laço, use `hbreak`.
- **Breakpoint em `app_main` depois de `mon reset halt` não para.** O
  `app_main` roda uma vez, na inicialização. Após `mon reset halt` e `c`, o
  OpenOCD mostrou `Debug controller was reset / Core was reset`, e o programa
  rodou sem parar no breakpoint. A hipótese, não confirmada, é que o reset do
  controlador de debug durante o boot apaga os breakpoints de hardware. Para
  depurar o laço do `blink`, basta parar o programa em execução e usar
  `hbreak` numa linha do laço. Em aberto: chegar a `app_main` a partir do
  reset.
- **`Note: breakpoint 1 also set at pc ...`.** Indica dois breakpoints no
  mesmo endereço, que ocupam os dois breakpoints de hardware. Use `delete`
  antes de criar novos.
- **Parar com `Ctrl+C` cai na tarefa `IDLE0`**, em
  `esp_cpu_wait_for_intr()`. É onde a CPU passa a maior parte do tempo.
  `info threads` e `thread 3` levam à tarefa `"main"`.

## Problemas encontrados

1. **Não havia driver no repositório.** `grep` por "dirtyjtag" não retornou
   nada em `configure.ac`, `interfaces.c` ou `drivers/`. O repositório DirtyJTAG
   clonado é só firmware. Solução: o driver deste documento.

2. **Fork do jeanthom não serve como está.** O fork é WIP. Na leitura do
   código encontrei: `printf` de depuração no meio do scan; `assert` no lugar de
   tratamento de erro nas transferências USB; TRST/SRST enviados sem inversão
   (são ativos em nível baixo, então "assert" deixava o pino alto); estado do
   TAP deixado em `DREXIT1` após o scan, que causa
   `FATAL: unstable state "DREXIT1" in tap_move_ndx()`. O driver novo corrige
   esses pontos. O comportamento de TRST/SRST não foi testado em hardware.

3. **Build com CMake instala em `/usr/local`.** `cmake/configure.cmake` fixa
   `pkgdatadir` e `bindir` em `/usr/local`. `-DCMAKE_INSTALL_PREFIX` e
   `cmake --install --prefix` não mudam isso, e o binário procuraria os scripts
   em `/usr/local/share/openocd`. A instalação falhou por falta de permissão
   (nada foi escrito fora do prefixo). Solução: usar autotools com `--prefix`.

4. **Aviso `binary version doesn't match the .cfg file version`.** O
   `make install` gera `esp_version.cfg` chamando `guess-rev.sh`. O
   `Makefile.am` da raiz chamava o script sem o diretório do código-fonte, e o
   script rodava `git describe` no diretório atual. Num build fora do
   repositório, ele devolvia `-snapshot`, e o arquivo ficava com
   `v0.12.0-snapshot`. O `src/Makefile.am` já passava o diretório, por isso o
   binário tinha a versão certa e o `.cfg` não. Corrigido no `Makefile.am`
   (`guess-rev.sh $(srcdir)`). O `make install` agora grava
   `v0.12.0-esp32-20260831`, e o aviso não aparece. O hook também grava uma
   cópia em `tcl/target/esp_version.cfg` dentro do repositório; esse arquivo
   agora está no `.gitignore`.

5. **`Error: couldn't bind telnet to socket on port 4444: Address already in
   use`.** Outro programa usava a porta 4444 no ambiente dos testes. Não era
   o driver. Solução: mudar as portas do OpenOCD (`gdb port 3334`,
   `telnet port 4445`, `tcl port 6667`, ver exemplos acima). Para checar quem
   usa a porta: `ss -ltnp | grep 4444`.

6. **`ESP32_ONLYCPU` não existe nesta versão do `esp32.cfg`.** A variável é
   `_ONLYCPU` (padrão `0x03`; `1` deixa só o `cpu0`).

7. **`Debug adapter doesn't support any transports?`** O
   `-c "transport select jtag"` precisa vir depois do
   `-f interface/dirtyjtag.cfg`, porque o driver só é carregado nesse arquivo.

8. **`[esp32.cpu1] Unexpected OCD_ID = 00000000` / `Examination failed`.**
   Os dois TAPs aparecem na cadeia JTAG com o mesmo IDCODE, mas o `cpu1` não
   responde no debug. Não foi possível confirmar a causa sem outro adaptador
   para comparar. O `cpu0` funciona normalmente. Solução de contorno:
   `-c "set _ONLYCPU 1"`. Com isso resta o aviso
   `AUTO auto0.tap - use "jtag newtap ..."`, inofensivo, porque o segundo TAP
   da cadeia fica sem uso.

9. **Aviso `auto-selecting transport "jtag"`.** Cosmético. Some com
   `-c "transport select jtag"` (depois do `-f interface/dirtyjtag.cfg`).

10. **Avisos `DEPRECATED! use 'gdb port'`.** Use `gdb port`, `telnet port` e
    `tcl port` em vez de `gdb_port`, `telnet_port` e `tcl_port`.

11. **GDB: `Remote replied unexpectedly to 'vMustReplyEmpty': ...` (respostas
    deslocadas em um pacote).** O log do GDB (`set debug remote 1`) mostrou o
    `qSupported` enviado duas vezes. O OpenOCD demorou cerca de 4 s para
    responder ao primeiro (aviso `keep_alive() was not invoked in the 1000 ms
    timelimit ... (3988 ms)`), então o GDB reenviou o pacote e a resposta
    duplicada foi lida como resposta da pergunta seguinte. Também apareceu
    `GDB missing ack(2) - assumed good`.

12. **Causa do atraso: sondagem de flash ao conectar o GDB.** O evento
    `gdb-attach` do `esp_common.cfg` sonda os bancos de flash (`esp32.irom`,
    `esp32.drom`) para montar o mapa de memória
    (`Flash mapping 1: 0x20020 -> 0x400d0020`). Por JTAG a 1 MHz com este
    driver (cada operação é uma ida e volta USB) isso leva alguns segundos.
    Solução usada: `-c "set ESP_FLASH_SIZE 0"`, que não cria bancos de flash.
    Efeito colateral: o GDB não grava nem lê flash pelo OpenOCD, e os
    breakpoints ficam só de hardware (máximo 2). Alternativa: manter a flash e
    aumentar a velocidade (`adapter speed 1500`), sem garantia de resolver. O
    driver limita a velocidade em 1500 kHz, valor do firmware STM32. Não
    verifiquei o limite do pico-dirtyJtag. Otimizar o número de transferências
    USB do driver também reduziria o atraso.
    O modo de conexão não era a causa: com `ESP_FLASH_SIZE 0`, tanto
    `target remote` quanto `target extended-remote` funcionam.

13. **GDB genérico: `Remote 'g' packet reply is too long (expected 388 bytes,
    got 420 bytes)`.** O `xtensa-esp-elf-gdb-no-python` não conhece o conjunto
    de registradores do ESP32. Solução: usar o `xtensa-esp32-elf-gdb`, do mesmo
    diretório (`~/.espressif/tools/xtensa-esp-elf-gdb/<versão>/xtensa-esp-elf-gdb/bin/`).
    Esse diretório tem um lançador por chip (`esp32`, `esp32s2`, `esp32s3`),
    os GDBs com Python (`xtensa-esp-elf-gdb-3.8` a `-3.14`) e o
    `-no-python`.

14. **`warning: Section .debug_aranges ... does not exists, ignoring`.** Aviso do
    GDB ao ler o ELF. Não impediu a depuração. Se atrapalhar a leitura de
    símbolos, recompile com `idf.py fullclean build`.

15. **Avisos do OpenOCD ao conectar o GDB.**
    - `Warn : No symbols for FreeRTOS!`: o OpenOCD tentou usar o suporte a
      FreeRTOS antes de o GDB informar os símbolos do kernel (lidos do ELF).
      Aparece na conexão ou após `mon reset halt`. É momentâneo: as tarefas
      aparecem depois (`Thread 3 "main"`, `Thread 2 "IDLE0"`). Só indica
      problema se `info threads` mostrar uma única thread sem nome; aí o GDB
      está sem o ELF, ou o ELF não é o gravado no chip.
    - `Warn : Prefer GDB command "target extended-remote :3334" instead of
      "target remote :3334"`: aparece com `target remote`. Some com
      `target extended-remote :3334`. A mensagem do GDB
      (`Remote debugging using :3334`) é a mesma nos dois modos; para saber o
      modo em uso, veja se esse aviso aparece no console do OpenOCD.

## O que foi testado

Com Pico (pico-dirtyJtag) e ESP32:

- detecção dos TAPs e leitura do IDCODE `0x120034e5`;
- `init`, `halt`, `reg pc`, leitura da revisão do chip e da causa do reset;
- `shutdown` limpo, com o binário instalado num prefixo próprio
  (`--prefix=$HOME/opt/openocd-dirtyJtag`);
- sessão de GDB (`xtensa-esp32-elf-gdb`) conectada ao OpenOCD, com símbolos
  do `blink.elf`: o programa parou em `esp_cpu_wait_for_intr()`
  (`cpu.c:64`), com `ESP_FLASH_SIZE 0` e `_ONLYCPU 1`;
- `mon reset halt` (PC em `0x40000400`, `Software core reset`);
- breakpoint de hardware (`thb`) na linha 15 do `blink_main.c`, atingido na
  tarefa `"main"`;
- leitura de `GPIO_OUT_REG` (`0x00000000` antes, `0x00000004` depois do
  `next`), com o LED da placa acendendo;
- `hbreak` parando a cada volta do laço;
- `Ctrl+C` parando o programa em execução.

Não testado: gravação em flash pelo OpenOCD, parar em `app_main` a partir do
reset (ver "Comportamentos observados"), `watch`, TRST/SRST, velocidades
acima de 1000 kHz, outros adaptadores DirtyJTAG (STM32F1) e o build com
CMake.
