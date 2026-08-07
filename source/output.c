#include "output.h"
#include "coordinates.h"
#include <math.h>
#include <time.h>

#define RAD2DEG (180.0 / M_PI)

void e1b_output_nmea(const pvt_solution_t *sol, double tow, FILE *out)
{
    if (!sol->valid) return;
    
    double ecef[3] = {sol->x, sol->y, sol->z};
    double lla[3]; /* lat(rad), lon(rad), alt(m) */
    
    /* Use the xyz2llh function from libgnss-util */
    xyz2llh(ecef, lla);
    
    double lat_deg = lla[0] * RAD2DEG;
    double lon_deg = lla[1] * RAD2DEG;
    
    char lat_dir = lat_deg >= 0 ? 'N' : 'S';
    char lon_dir = lon_deg >= 0 ? 'E' : 'W';
    
    lat_deg = fabs(lat_deg);
    lon_deg = fabs(lon_deg);
    
    int lat_d = (int)lat_deg;
    double lat_m = (lat_deg - lat_d) * 60.0;
    
    int lon_d = (int)lon_deg;
    double lon_m = (lon_deg - lon_d) * 60.0;
    
    /* Convert TOW to UTC time (approximate without leap seconds for simple NMEA) */
    int tow_int = (int)tow;
    int hour = (tow_int / 3600) % 24;
    int min = (tow_int / 60) % 60;
    int sec = tow_int % 60;
    
    /* Construct $GPGGA */
    char buf[128];
    int len = snprintf(buf, sizeof(buf), 
        "GPGGA,%02d%02d%02d.00,%02d%07.4f,%c,%03d%07.4f,%c,1,04,%.1f,%.1f,M,0.0,M,,",
        hour, min, sec,
        lat_d, lat_m, lat_dir,
        lon_d, lon_m, lon_dir,
        sol->pdop, lla[2]);
    
    /* Calculate checksum */
    unsigned char chk = 0;
    for (int i = 0; i < len; i++) {
        chk ^= buf[i];
    }
    
    fprintf(out, "$%s*%02X\r\n", buf, chk);
    fflush(out);
}

void e1b_output_rinex_header(FILE *out)
{
    fprintf(out, "%9s%11s%-20s%-20s%-20s\n", "3.04", "", "OBSERVATION DATA", "E: GALILEO", "RINEX VERSION / TYPE");
    fprintf(out, "%-20s%-20s%-20s%-20s\n", "libgnss-recv-e1b", "libgnss-recv-e1b", "20260804", "PGM / RUN BY / DATE");
    fprintf(out, "%-60s%-20s\n", "MARKER NAME", "MARKER NAME");
    fprintf(out, "%-60s%-20s\n", "OBSERVER / AGENCY", "OBSERVER / AGENCY");
    fprintf(out, "%-60s%-20s\n", "REC # / TYPE / VERS", "REC # / TYPE / VERS");
    fprintf(out, "%-60s%-20s\n", "ANT # / TYPE", "ANT # / TYPE");
    fprintf(out, "%14.4f%14.4f%14.4f%-18s%-20s\n", 0.0, 0.0, 0.0, "", "APPROX POSITION XYZ");
    fprintf(out, "%14.4f%14.4f%14.4f%-18s%-20s\n", 0.0, 0.0, 0.0, "", "ANTENNA: DELTA H/E/N");
    fprintf(out, "%-6s%4s%6s%4s%-38s%-20s\n", "E", "3", "C1C", "L1C", "D1C", "SYS / # / OBS TYPES");
    fprintf(out, "%-60s%-20s\n", "", "END OF HEADER");
    fflush(out);
}
