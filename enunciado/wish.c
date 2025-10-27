#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>

#define MAX_LINE 512
#define MAX_ARGS 64
#define MAX_PATHS 64
#define MAX_COMMANDS 64

// Variables globales
char *search_paths[MAX_PATHS];
int num_paths = 0;

// Mensaje de error estándar
void print_error() {
    char error_message[30] = "An error has occurred\n";
    write(STDERR_FILENO, error_message, strlen(error_message));
}

// Comando built-in: exit
int builtin_exit(char **args) {
    if (args[1] != NULL) {
        print_error();
        return 1;
    }
    // Liberar memoria antes de salir
    for (int i = 0; i < num_paths; i++) {
        free(search_paths[i]);
    }
    exit(0);
}

// Comando built-in: cd
int builtin_cd(char **args) {
    if (args[1] == NULL || args[2] != NULL) {
        print_error();
        return 1;
    }
    if (chdir(args[1]) != 0) {
        print_error();
        return 1;
    }
    return 0;
}

// Comando built-in: path
int builtin_path(char **args) {
    // Limpiar paths existentes
    for (int i = 0; i < num_paths; i++) {
        free(search_paths[i]);
        search_paths[i] = NULL;
    }
    num_paths = 0;
    
    // Agregar nuevos paths
    for (int i = 1; args[i] != NULL; i++) {
        if (num_paths < MAX_PATHS) {
            search_paths[num_paths] = strdup(args[i]);
            num_paths++;
        }
    }
    return 0;
}

// Buscar ejecutable en los paths
char* find_executable(char *cmd) {
    static char path[MAX_LINE];
    
    // Si el comando contiene '/', no usar path
    if (strchr(cmd, '/') != NULL) {
        return NULL;
    }
    
    // Buscar en los search paths
    for (int i = 0; i < num_paths; i++) {
        snprintf(path, MAX_LINE, "%s/%s", search_paths[i], cmd);
        if (access(path, X_OK) == 0) {
            return path;
        }
    }
    
    return NULL;
}

// Verificar si es comando built-in
int is_builtin(char *cmd) {
    return (strcmp(cmd, "exit") == 0 || 
            strcmp(cmd, "cd") == 0 || 
            strcmp(cmd, "path") == 0);
}

// Ejecutar comando built-in
int execute_builtin(char **args) {
    if (args[0] == NULL) {
        return 0;
    }
    
    if (strcmp(args[0], "exit") == 0) {
        return builtin_exit(args);
    }
    if (strcmp(args[0], "cd") == 0) {
        return builtin_cd(args);
    }
    if (strcmp(args[0], "path") == 0) {
        return builtin_path(args);
    }
    
    return -1; // No es built-in
}

// Parsear argumentos de un comando (maneja redirección)
int parse_command(char *cmd, char **args, char **output_file) {
    int argc = 0;
    int redirect_found = 0;
    *output_file = NULL;
    
    char *token = strtok(cmd, " \t\n\r");
    
    while (token != NULL && argc < MAX_ARGS - 1) {
        if (strcmp(token, ">") == 0) {
            if (redirect_found) {
                // Múltiples redirecciones = error
                return -1;
            }
            if (argc == 0) {
                // Redirección sin comando antes = error
                return -1;
            }
            redirect_found = 1;
            token = strtok(NULL, " \t\n\r");
            if (token == NULL) {
                // Sin archivo después de >
                return -1;
            }
            *output_file = token;
            token = strtok(NULL, " \t\n\r");
            if (token != NULL) {
                // Más tokens después del archivo de redirección
                return -1;
            }
            break;
        }
        args[argc++] = token;
        token = strtok(NULL, " \t\n\r");
    }
    
    args[argc] = NULL;
    return argc;
}

// Ejecutar un solo comando con posible redirección
int execute_single_command(char *cmd_str) {
    char *args[MAX_ARGS];
    char *output_file = NULL;
    
    // Crear copia para no modificar original
    char cmd_copy[MAX_LINE];
    strncpy(cmd_copy, cmd_str, MAX_LINE - 1);
    cmd_copy[MAX_LINE - 1] = '\0';
    
    // Parsear comando
    int argc = parse_command(cmd_copy, args, &output_file);
    
    if (argc < 0) {
        print_error();
        return 1;
    }
    
    if (argc == 0) {
        return 0; // Comando vacío
    }
    
    // Verificar si es built-in
    if (is_builtin(args[0])) {
        if (output_file != NULL) {
            // No redirigir built-ins según las especificaciones
            return execute_builtin(args);
        }
        return execute_builtin(args);
    }
    
    // Buscar ejecutable
    char *executable = find_executable(args[0]);
    if (executable == NULL) {
        print_error();
        return 1;
    }
    
    // Crear proceso hijo
    pid_t pid = fork();
    
    if (pid < 0) {
        print_error();
        return 1;
    } else if (pid == 0) {
        // PROCESO HIJO
        
        // Manejar redirección si existe
        if (output_file != NULL) {
            int fd = open(output_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) {
                print_error();
                exit(1);
            }
            // Redirigir stdout y stderr al archivo
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            close(fd);
        }
        
        // Ejecutar comando
        execv(executable, args);
        
        // Si llegamos aquí, execv falló
        print_error();
        exit(1);
    }
    
    // PROCESO PADRE - retornar PID para esperar después
    return pid;
}

// Parsear línea en comandos separados por &
int parse_parallel_commands(char *line, char **commands) {
    int num_cmds = 0;
    char *cmd = strtok(line, "&");
    
    while (cmd != NULL && num_cmds < MAX_COMMANDS) {
        // Eliminar espacios al inicio y final
        while (*cmd == ' ' || *cmd == '\t') cmd++;
        
        if (strlen(cmd) > 0) {
            commands[num_cmds++] = cmd;
        }
        cmd = strtok(NULL, "&");
    }
    
    return num_cmds;
}

// Ejecutar línea completa (puede tener comandos paralelos)
void execute_line(char *line) {
    char *commands[MAX_COMMANDS];
    pid_t pids[MAX_COMMANDS];
    int num_pids = 0;
    
    // Crear copia de la línea
    char line_copy[MAX_LINE];
    strncpy(line_copy, line, MAX_LINE - 1);
    line_copy[MAX_LINE - 1] = '\0';
    
    // Parsear comandos paralelos
    int num_cmds = parse_parallel_commands(line_copy, commands);
    
    if (num_cmds == 0) {
        return; // Línea vacía
    }
    
    // Ejecutar cada comando
    for (int i = 0; i < num_cmds; i++) {
        // Si es built-in, ejecutar inmediatamente
        char temp[MAX_LINE];
        strncpy(temp, commands[i], MAX_LINE - 1);
        temp[MAX_LINE - 1] = '\0';
        
        char *args[MAX_ARGS];
        char *token = strtok(temp, " \t\n\r");
        int argc = 0;
        while (token != NULL && argc < MAX_ARGS - 1) {
            args[argc++] = token;
            token = strtok(NULL, " \t\n\r");
        }
        args[argc] = NULL;
        
        if (argc > 0 && is_builtin(args[0])) {
            execute_builtin(args);
        } else {
            // Comando externo - ejecutar y guardar PID
            int result = execute_single_command(commands[i]);
            if (result > 1) { // Es un PID válido
                pids[num_pids++] = result;
            }
        }
    }
    
    // Esperar a que todos los procesos hijos terminen
    for (int i = 0; i < num_pids; i++) {
        waitpid(pids[i], NULL, 0);
    }
}

// Modo interactivo
void interactive_mode() {
    char *line = NULL;
    size_t len = 0;
    
    while (1) {
        printf("wish> ");
        fflush(stdout);
        
        ssize_t read = getline(&line, &len, stdin);
        
        if (read == -1) {
            // EOF (Ctrl+D)
            break;
        }
        
        execute_line(line);
    }
    
    free(line);
}

// Modo batch
void batch_mode(char *filename) {
    FILE *file = fopen(filename, "r");
    if (file == NULL) {
        print_error();
        exit(1);
    }
    
    char *line = NULL;
    size_t len = 0;
    
    while (getline(&line, &len, file) != -1) {
        execute_line(line);
    }
    
    free(line);
    fclose(file);
}

int main(int argc, char *argv[]) {
    // Inicializar path por defecto: solo /bin
    search_paths[0] = strdup("/bin");
    num_paths = 1;
    
    if (argc == 1) {
        // Modo interactivo
        interactive_mode();
    } else if (argc == 2) {
        // Modo batch
        batch_mode(argv[1]);
    } else {
        // Error: demasiados argumentos
        print_error();
        exit(1);
    }
    
    // Liberar memoria
    for (int i = 0; i < num_paths; i++) {
        free(search_paths[i]);
    }
    
    return 0;
}