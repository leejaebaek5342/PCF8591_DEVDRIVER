#include <linux/module.h>
#include <linux/init.h>
#include <linux/i2c.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/string.h>

#define DRIVER_NAME     "pcf8591"
#define DEVICE_NAME     "pcf8591"
#define CLASS_NAME      "pcf8591_class"

#define PCF8591_MAX_CH  4

/* PCF8591 control byte bit */
#define PCF8591_CTRL_CH_MASK     0x03
#define PCF8591_MODE_SINGLE      0x00
#define BUFFER_SIZE              256

struct pcf8591_data {
    struct i2c_client *client;     /* client->addr 이 I2C 주소 (0x48) */

    dev_t dev_num;
    struct cdev cdev;
    struct class *class;
    struct device *device;

    u8 current_channel;
};

static struct pcf8591_data *g_data;

/* =========================
 * PCF8591 I2C 제어 함수
 * ========================= */

static int pcf8591_read_channel(struct pcf8591_data *data, u8 channel)
{
    int ret;
    int dummy;
    int value;
    u8 control;

    if (!data || !data->client)
        return -ENODEV;

    if (channel >= PCF8591_MAX_CH)
        return -EINVAL;

    /*
     * control byte:
     * bit6 = DAC off
     * bit5~4 = single-ended mode
     * bit3 = auto increment off
     * bit1~0 = channel
     */
    control = PCF8591_MODE_SINGLE | (channel & PCF8591_CTRL_CH_MASK);

    ret = i2c_smbus_write_byte(data->client, control);
    if (ret < 0)
        return ret;

    /*
     * PCF8591은 채널 선택 직후 첫 read가 이전 변환값일 수 있음
     * 그래서 dummy read 한 번 수행
     */
    dummy = i2c_smbus_read_byte(data->client);
    if (dummy < 0)
        return dummy;

    value = i2c_smbus_read_byte(data->client);
    if (value < 0)
        return value;

    return value;   /* 0 ~ 255 */
}

/* =========================
 * Character Device fops
 * ========================= */

static int pcf8591_open(struct inode *inode, struct file *file)
{
    /*
     * 이 open된 파일에 디바이스 데이터를 연결한다.
     * read/write가 file->private_data로 data를 꺼내 쓰므로
     * 이 줄이 없으면 NULL 역참조로 커널 oops 발생.
     */
    file->private_data = g_data;
    pr_info("pcf8591 open\n");
    return 0;
}

static int pcf8591_release(struct inode *inode, struct file *file)
{
    pr_info("pcf8591 release\n");
    return 0;
}

/*
 * read: 현재 선택된 채널의 ADC 값을 "CHn=value\n" 형식으로 반환한다.
 *   file  → open된 /dev/pcf8591 파일 객체
 *   buf   → 유저 프로그램이 값을 받을 버퍼 주소
 *   count → 유저가 요청한 최대 바이트 수
 *   ppos  → 파일 offset (0보다 크면 EOF 처리, cat의 무한 read 방지)
 */

static ssize_t pcf8591_read(struct file *file,
                            char __user *buf,
                            size_t count,
                            loff_t *ppos)
{
    struct pcf8591_data *data = file->private_data;
    int value;
    char kbuf[32];
    int len;

    if (*ppos > 0)
        return 0;

    value = pcf8591_read_channel(data, data->current_channel);
    if (value < 0)
        return value;

    len = snprintf(kbuf, sizeof(kbuf),
                   "CH%d=%d\n",
                   data->current_channel,
                   value);

    if (count < len)
        return -EINVAL;

    if (copy_to_user(buf, kbuf, len))
        return -EFAULT;

    *ppos += len;

    return len;
}

/*
 * write: 유저가 "0" ~ "3" 문자열을 쓰면 ADC 채널을 변경한다.
 *   file  → open된 /dev/pcf8591 파일 객체
 *   buf   → 유저 프로그램이 보낸 데이터 주소
 *   count → 유저가 보낸 바이트 수
 *   ppos  → 파일 offset
 */
static ssize_t pcf8591_write(struct file *file, const char __user *buf,
                             size_t count,
                             loff_t *ppos)
{
    struct pcf8591_data *data = file->private_data;
    char kernel_buffer[BUFFER_SIZE];

    if (count < 1)
        return -EINVAL;

    /* NUL 종료 공간 확보를 위해 count는 BUFFER_SIZE - 1 이하여야 함 */
    if (count > BUFFER_SIZE - 1)
        return -EINVAL;

    if (copy_from_user(kernel_buffer, buf, count))
        return -EFAULT;

    kernel_buffer[count] = '\0';

    /* "0" ~ "3" (개행 포함 허용) 만 유효한 채널 입력 */
    if (kernel_buffer[0] >= '0' &&
        kernel_buffer[0] < '0' + PCF8591_MAX_CH &&
        (kernel_buffer[1] == '\0' || kernel_buffer[1] == '\n'))
        data->current_channel = kernel_buffer[0] - '0';
    else
        return -EINVAL;

    return count;
}

static const struct file_operations pcf8591_fops = {
    .owner   = THIS_MODULE,
    .open    = pcf8591_open,
    .read    = pcf8591_read,
    .write   = pcf8591_write,
    .release = pcf8591_release,
};

/* =========================
 * Character Device 생성/삭제
 * ========================= */

static int pcf8591_chrdev_create(struct pcf8591_data *data)
{
    int ret;

    /* 커널에서 빈 major 번호 할당 받기 */
    ret = alloc_chrdev_region(&data->dev_num, 0, 1, DEVICE_NAME);
    if (ret < 0)
        return ret;

    cdev_init(&data->cdev, &pcf8591_fops);
    data->cdev.owner = THIS_MODULE;

    ret = cdev_add(&data->cdev, data->dev_num, 1);
    if (ret < 0)
        goto err_unregister;

    /*
     * class_create()는 /dev 장치 파일을 자동 생성하기 위해
     * /sys/class에 장치 분류를 만드는 함수.
     * device_create()가 그 class를 이용해 실제 /dev/pcf8591을 만든다.
     */
    data->class = class_create(CLASS_NAME);
    if (IS_ERR(data->class)) {
        ret = PTR_ERR(data->class);
        goto err_cdev;
    }

    data->device = device_create(data->class,
                                 NULL,
                                 data->dev_num,
                                 NULL,
                                 DEVICE_NAME);
    if (IS_ERR(data->device)) {
        ret = PTR_ERR(data->device);
        goto err_class;
    }

    pr_info("created /dev/%s major=%d minor=%d\n",
            DEVICE_NAME,
            MAJOR(data->dev_num),
            MINOR(data->dev_num));

    return 0;

err_class:
    class_destroy(data->class);

err_cdev:
    cdev_del(&data->cdev);

err_unregister:
    unregister_chrdev_region(data->dev_num, 1);

    return ret;
}

static void pcf8591_chrdev_destroy(struct pcf8591_data *data)
{
    device_destroy(data->class, data->dev_num);
    class_destroy(data->class);
    cdev_del(&data->cdev);
    unregister_chrdev_region(data->dev_num, 1);
}

/* =========================
 * I2C Driver probe/remove
 * ========================= */

static int pcf8591_probe(struct i2c_client *client)
{
    struct pcf8591_data *data;
    int ret;

    pr_info("pcf8591 probe addr=0x%x\n", client->addr);

    data = devm_kzalloc(&client->dev, sizeof(*data), GFP_KERNEL);
    if (!data)
        return -ENOMEM;

    data->client = client;
    data->current_channel = 0;

    /*
     * 이 PCF8591 장치(client)에
     * 내가 만든 pcf8591_data 구조체(data)를 연결해둔다.
     */
    i2c_set_clientdata(client, data);
    g_data = data;

    ret = pcf8591_chrdev_create(data);
    if (ret < 0) {
        pr_err("failed to create char device\n");
        return ret;
    }

    pr_info("pcf8591 driver loaded\n");

    return 0;
}

static void pcf8591_remove(struct i2c_client *client)
{
    struct pcf8591_data *data = i2c_get_clientdata(client);

    pcf8591_chrdev_destroy(data);
    g_data = NULL;

    pr_info("pcf8591 driver removed\n");
}

/* Device Tree 방식용 */
static const struct of_device_id pcf8591_of_match[] = {
    { .compatible = "jambaek,pcf8591" },
    { }
};
MODULE_DEVICE_TABLE(of, pcf8591_of_match);

static struct i2c_driver pcf8591_driver = {
    .driver = {
        .name = DRIVER_NAME,
        .of_match_table = pcf8591_of_match,
    },
    .probe = pcf8591_probe,
    .remove = pcf8591_remove,
};

module_i2c_driver(pcf8591_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("JAMBAEK");
MODULE_DESCRIPTION("PCF8591 I2C ADC/DAC Character Device Driver");